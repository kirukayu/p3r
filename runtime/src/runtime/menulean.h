/* menulean.h (P3R fork): gpu_menu_lean (o2n/config.h, notes/lean/pages). A part of nvn_dk.c, included behind the portraits. The pause menu's pages without the work that repeats, that nobody sees, or that several passes over the
 * whole screen do one after the other. The same bytes in every picture that is left behind, unless a line below says who could tell. A bit of g_o2n_ml_on each:
 *
 * ML_VEIL    the hidden view (gpu_unseen's first part) is left out behind the field's own signs too: they are drawn into the window's picture before the menu's background, and gpu_unseen asked for the background to be the first. And what
 *            is still made of its empty picture: the half-size pictures (black over a clear to black) and the exposure's histogram (of the same black with the same numbers).
 * ML_BACK    the water behind every page: eight draws in one (nvn_menu.c).
 * ML_ALPHA   the hero's blur (nine reads) of which only the alpha is written, the middle read's own: that read alone.
 * ML_EDGE    the page's soft edge (17 reads), blended by the hero's alpha: nothing where he does not stand, one read where the mask is 0.
 * ML_WATER   the background's light on the water, four turned pictures at every pixel: the same on every frame of a page, kept in a picture of its own.
 * ML_HERO    the hero over the page, and the copy of the page he goes over, in one draw.
 * ML_SHOT    the picture taken of him: the scene's alpha goes in with the outline's smoothing, and nobody's half-size picture is not made.
 * ML_GBUF    the five surfaces of that scene which nobody reads are not written.
 * ML_PAPER   the picture of the world in the menu's two colours, made anew every frame of a photograph that was taken when the menu opened: kept.
 * ML_LUT     each grading table is kept on its own (gpu_lut_keep knows one; a picture taken beside the main view has another).
 *
 * Whatever a draw needs is tested before anything is left out: the shaders, the bytes of its numbers and vertices, the targets, the states. Where several draws go into one, the list is read ahead of from the first one to the last, with
 * everything they bind on the way (MlSeen); if anything stands between them that is not a binding, or one of them is not as it always was, all of them go out as the game has them. Service thread. */

/* ML_VEIL .. ML_ALL, ML_IS_*, the switch: in nvn_dk.c in front of the loader, which marks the shaders. */
/* g_o2n_ml_n: draws or frames taken */
enum { MLN_VEIL, MLN_BACK, MLN_ALPHA, MLN_EDGE, MLN_WATER, MLN_RIPPLES, MLN_HERO, MLN_OUTLINE, MLN_HALF, MLN_GBUF, MLN_LUT, MLN_BROKE, MLN_BLACK, MLN_HISTOGRAM, MLN_PAPER, MLN_COUNT };
/* g_o2n_ml_no[part][why]: refused. ML_SHOT has two rows, the second one for the half-size picture */
enum { MLP_BACK, MLP_ALPHA, MLP_EDGE, MLP_WATER, MLP_HERO, MLP_OUTLINE, MLP_HALF, MLP_GBUF, MLP_PAPER, MLP_COUNT };
enum { MLW_STATE, MLW_LIST, MLW_SHAPE, MLW_NUMBERS, MLW_PICTURE, MLW_ROUND, MLW_SHADER, MLW_FIRST, MLW_COUNT }; /* a state; what follows in the list; the vertices; the uniform numbers; a texture or target; a colour that lies on the
                                                                                                                      border between two bytes; a module or the pass itself; the page has only begun to stand still */
volatile uint32_t g_o2n_ml_n[MLN_COUNT], g_o2n_ml_no[MLP_COUNT][MLW_COUNT];
volatile uint32_t g_o2n_ml_step; /* how far the last look at the water's eight draws came: the draw (1 to 8) that was not as it should be, 0 all were */

#define ML_DESC 249u /* a texture id of those the driver keeps for itself, next to MK_DESC */
#define ML_PLAIN 0x3FFFFFFFu /* a blend word without what lies above it */

/* What a draw has bound: now, or as the records ahead will have it. */
typedef struct {
    const NvnShader *s[2];   /* vertex, pixel; NULL: none, or not loaded */
    uint32_t others;         /* the other graphics stages with a program, a bit each */
    const NvnShader *gs;     /* the geometry shader, NULL none or not told */
    bool odd[2];             /* vertex, pixel: a program is bound, but what it is cannot be told */
    uint64_t ubo[2][3][2];   /* the game's slots 0 to 2: address, size */
    const uint8_t *table[2]; /* the tables of resources as they were at their bind */
    uint32_t table_n[2];
    uint64_t vb[2][2];       /* vertex buffers 0 and 1 */
    uint32_t attr[3], attr13, stream[4]; /* attributes 0 to 2 and 13; the first two buffers' strides and divisors */
    RecRenderTargets rt;
    uint32_t blend, color, mask, rast;
    DkViewport vp;
    DkScissor sc;
    const void *draw;        /* RecDraw or RecDrawIdx */
    uint32_t op;
} MlSeen;

static void ml_now(const NvnReplayState *rs, MlSeen *s)
{
    s->s[0] = stage_shader(rs, DkStage_Vertex);
    s->s[1] = stage_shader(rs, DkStage_Fragment);
    s->gs = stage_shader(rs, DkStage_Geometry);
    s->odd[0] = !s->s[0];
    s->odd[1] = !s->s[1] && rs->gprog[DkStage_Fragment];
    s->others = (rs->gprog[DkStage_Geometry] ? 1u << NVN_STAGE_GEOMETRY : 0u) | (rs->gprog[DkStage_TessCtrl] ? 1u << NVN_STAGE_TESS_CONTROL : 0u) | (rs->gprog[DkStage_TessEval] ? 1u << NVN_STAGE_TESS_EVALUATION : 0u);
    for (uint32_t st = 0; st < 2u; st++) {
        const uint32_t ns = st ? NVN_STAGE_FRAGMENT : NVN_STAGE_VERTEX;
        memcpy(s->ubo[st], rs->ubo[ns], sizeof(s->ubo[st]));
        s->table[st] = rs->srv_snap_ok[ns] ? rs->srv_snap[ns] : NULL;
        s->table_n[st] = rs->srv_snap_n[ns];
        s->vb[st][0] = rs->vb_addr[st];
        s->vb[st][1] = rs->vb_size[st];
    }
    for (uint32_t i = 0; i < 3u; i++) {
        s->attr[i] = i < rs->va_n ? rs->va_words[i] : 0u;
    }
    s->attr13 = rs->va_n > 13u ? rs->va_words[13] : 0u;
    for (uint32_t i = 0; i < 4u; i++) {
        s->stream[i] = i / 2u < rs->vs_n ? rs->vs_words[i] : 0u;
    }
    s->rt = rs->last_rt;
    s->blend = rs->qc_blend0;
    s->color = rs->qc_color;
    s->mask = rs->qc_chmask;
    memcpy(&s->rast, &rs->rast, 4);
    s->vp = rs->vp[0];
    s->sc = rs->sc[0];
    s->draw = NULL;
    s->op = 0;
}

/* On to the next draw of this submit. wide: clears and other targets may stand on the way (the caller asks for reads alone). False: the submit ends, or something else comes first. */
static bool ml_next(Ahead *a, MlSeen *s, bool wide)
{
    const uint32_t *r;
    for (uint32_t n = 0; n < 400u && (r = ahead_next(a)) != NULL; n++) {
        const uint32_t bytes = r[1];
        const void *const pl = r + 2;
        switch (r[0]) {
        case OP_PROGRAM: {
            const RecProgram *const p = pl;
            const NvnProgHost *const h = p->prog ? nvn_prog_host(p->prog) : NULL;
            for (uint32_t st = 0; st < 2u; st++) {
                if (p->stages >> st & 1u) {
                    s->s[st] = NULL;
                    for (uint32_t i = 0; h && h->state == 1u && i < h->n; i++) {
                        s->s[st] = h->sh[i] && h->sh[i]->dk_stage == (st ? DkStage_Fragment : DkStage_Vertex) ? h->sh[i] : s->s[st];
                    }
                    s->odd[st] = !s->s[st] && p->prog;
                }
            }
            const uint32_t rest = p->stages & (1u << NVN_STAGE_GEOMETRY | 1u << NVN_STAGE_TESS_CONTROL | 1u << NVN_STAGE_TESS_EVALUATION);
            s->others = p->prog ? s->others | rest : s->others & ~rest;
            if (rest & 1u << NVN_STAGE_GEOMETRY) {
                s->gs = NULL;
                for (uint32_t i = 0; h && h->state == 1u && i < h->n; i++) {
                    s->gs = h->sh[i] && h->sh[i]->dk_stage == DkStage_Geometry ? h->sh[i] : s->gs;
                }
            }
            break;
        }
        case OP_UBO: {
            const RecBuffer *const u = pl;
            if (u->stage < 2u && u->slot < 3u) {
                s->ubo[u->stage][u->slot][0] = u->addr;
                s->ubo[u->stage][u->slot][1] = u->size;
            } else if (u->stage < 2u && u->slot == O2N_PACK_SRV_UBO) {
                s->table[u->stage] = NULL; /* its copy comes next */
            }
            break;
        }
        case OP_SRV_SNAP: {
            const RecSrvSnap *const t = pl;
            if (t->stage < 2u && sizeof(*t) + t->size <= bytes - 8u) {
                s->table[t->stage] = t->data;
                s->table_n[t->stage] = t->size;
            }
            break;
        }
        case OP_VBUF: {
            const RecBuffer *const b = pl;
            if (b->slot < 2u) {
                s->vb[b->slot][0] = b->addr;
                s->vb[b->slot][1] = b->size;
            }
            break;
        }
        case OP_VATTRIB: {
            const RecWords *const w = pl;
            for (uint32_t i = 0; i < 3u; i++) {
                s->attr[i] = i < w->n ? w->words[i] : 0u;
            }
            s->attr13 = w->n > 13u ? w->words[13] : 0u;
            break;
        }
        case OP_VSTREAM: {
            const RecWords *const w = pl; /* two words a buffer */
            for (uint32_t i = 0; i < 4u; i++) {
                s->stream[i] = i / 2u < w->n ? w->words[i] : 0u;
            }
            break;
        }
        case OP_RENDER_TARGETS:
            s->rt = *(const RecRenderTargets *)pl;
            break;
        case OP_VIEWPORTS: {
            const RecFloats *const v = pl;
            if (!v->first && v->n) {
                s->vp.x = v->v[0];
                s->vp.y = v->v[1];
                s->vp.width = v->v[2];
                s->vp.height = v->v[3];
            }
            break;
        }
        case OP_SCISSORS: {
            const RecInts *const v = pl;
            if (!v->first && v->n) {
                s->sc = (DkScissor){(uint32_t)v->v[0], (uint32_t)v->v[1], (uint32_t)v->v[2], (uint32_t)v->v[3]};
            }
            break;
        }
        case OP_BLEND: {
            const RecWords *const w = pl;
            s->blend = (w->words[0] & 7u) ? s->blend : w->words[1];
            break;
        }
        case OP_COLOR:
            s->color = ((const RecWords *)pl)->words[0];
            break;
        case OP_CHMASK:
            s->mask = ((const RecWords *)pl)->words[0];
            break;
        case OP_POLYGON:
            s->rast = ((const RecWords *)pl)->words[0];
            break;
        case OP_MULTISAMPLE: {
            NvnMultisampleState m;
            memcpy(&m, ((const RecWords *)pl)->words, sizeof(m));
            if (m.samples > 1 || m.raster_samples > 1 || m.alpha_to_coverage || (m.coverage_to_color & NVN_MS_COV2COLOR_ON)) {
                return false;
            }
            break;
        }
        case OP_DEPTH_BOUNDS:
            if (((const RecWords *)pl)->words[0] && !wide) {
                return false;
            }
            break;
        case OP_DEPTH_RANGES:
        case OP_BARRIER:
        case OP_UBO_SNAP:
        case OP_SSBO:
        case OP_TEXTURE:
        case OP_IMAGE:
        case OP_DEPTH_STENCIL:
        case OP_STENCIL:
        case OP_POLY_OFFSET:
        case OP_PRIM_RESTART:
        case OP_TEX_POOL:
        case OP_SAMP_POOL:
            break;
        case OP_CLEAR_COLOR:
        case OP_CLEAR_DS:
            if (!wide) {
                return false;
            }
            break;
        case OP_DRAW:
        case OP_DRAW_IDX:
            s->draw = pl;
            s->op = r[0];
            return true;
        default:
            return false;
        }
    }
    return false;
}

static uint32_t ml_word(const MlSeen *s, uint32_t st, uint32_t off)
{
    uint32_t w = 0;
    if (s->table[st] && !(off & 3u) && off + 4u <= s->table_n[st]) {
        memcpy(&w, s->table[st] + off, 4);
    }
    return w;
}

/* The handle of a shader's texture binding, as c2tex_handle makes it; only out of a table (0: another way, or none). */
static uint32_t ml_tex(const MlSeen *s, uint32_t st, const NvnC2Tex *t)
{
    if (!(t->kind & O2N_PACK_C2_SRV) || (t->kind & O2N_PACK_C2_AS_IMAGE)) {
        return 0;
    }
    const uint32_t kind = t->kind & O2N_PACK_C2_KIND, h = ml_word(s, st, t->tex);
    return h | (kind == O2N_PACK_C2_SAMPLER ? ml_word(s, st, t->samp) : kind == O2N_PACK_C2_SAMP_ID ? ml_word(s, st, t->samp) << 20 : kind == O2N_PACK_C2_SAMP_IMM ? (uint32_t)t->samp << 20 : 0u);
}

static uint32_t ml_handle(const MlSeen *s, uint32_t st, uint32_t binding)
{
    for (uint32_t k = 0; s->s[st] && k < s->s[st]->nc2tex; k++) {
        if (s->s[st]->c2tex[k].binding == binding && !(s->s[st]->c2tex[k].kind & O2N_PACK_C2_AS_IMAGE)) {
            return ml_tex(s, st, &s->s[st]->c2tex[k]);
        }
    }
    return 0;
}

/* The texture behind a handle, read as it is: its first level, no other format. */
static uint32_t ml_slot(uint32_t handle)
{
    const NvnRegEntry *const e = (handle & 0xFFFFFu) ? nvn_reg_find(false, handle & 0xFFFFFu) : NULL;
    const NvnTexHost *const t = e ? nvn_tex_host(e->slot) : NULL;
    if (!t || !t->ok || t->buffer || t->samples > 1u || ((e->view.set & NVN_VIEW_LEVELS) && e->view.base_level) || ((e->view.set & NVN_VIEW_LAYERS) && e->view.min_layer) || ((e->view.set & NVN_VIEW_FORMAT) && e->view.format != t->format) ||
        t->has_swizzle || (e->view.set & NVN_VIEW_SWIZZLE)) {
        return 0;
    }
    return e->slot;
}

static bool ml_bytes(uint64_t gpu, uint32_t n, void *to)
{
    const uint8_t *const p = gpu && !fold_gpu_pending(gpu, gpu + n) ? fold_cpu(gpu, n) : NULL; /* not what the GPU has yet to write */
    if (p) {
        memcpy(to, p, n);
    }
    return p != NULL;
}

/* Rows of a uniform buffer in the game's slot k. */
static bool ml_rows(const MlSeen *s, uint32_t st, uint32_t k, uint32_t row, uint32_t n, float *to)
{
    const uint64_t *const u = s->ubo[st][k];
    return u[0] && u[1] >= (row + n) * 16u && ml_bytes(u[0] + row * 16u, n * 16u, to);
}

/* The one colour target of 8 bits a channel, whole, and no depth. */
static const NvnTexHost *ml_target(const RecRenderTargets *t)
{
    const NvnTexHost *const h = t->ncolor == 1u && t->color[0].tex && !t->depth.tex ? nvn_tex_host(t->color[0].tex) : NULL;
    const NvnView *const v = &t->color[0].view;
    return h && h->ok && !h->fini && !h->buffer && h->samples <= 1u && h->layers <= 1u && (h->format == 0x25u || h->format == 0x9Au) && !((v->set & NVN_VIEW_LEVELS) && v->base_level) && !((v->set & NVN_VIEW_LAYERS) && v->min_layer) &&
                   !((v->set & NVN_VIEW_FORMAT) && v->format != h->format)
               ? h
               : NULL;
}

/* The whole target is the viewport, nothing is cut, and the four channels are written (or the ones asked for). blend: the word, ~0 none. */
static bool ml_whole(const MlSeen *s, const NvnTexHost *h, uint32_t blend, uint32_t mask)
{
    DkColorState cs;
    memcpy(&cs, &s->color, 4);
    const bool on = (cs.blendEnableMask & 1u) != 0;
    return cs.logicOp == DkLogicOp_Copy && (!cs.alphaCompareOp || cs.alphaCompareOp == DkCompareOp_Always) && (s->mask & 0xFu) == mask && (blend == ~0u ? !on : on && (s->blend & ML_PLAIN) == blend) && s->vp.x == 0.0f && s->vp.y == 0.0f &&
           s->vp.width == (float)h->width && s->vp.height == (float)h->height && !s->sc.x && !s->sc.y && s->sc.width >= h->width && s->sc.height >= h->height && !s->others && s->s[0] && s->s[1];
}

/* A frame dump shows the game's own draws, but for a test that sets ML_DUMP. */
static bool ml_dumps(void)
{
    return !ddv_running() || (g_ml_live & ML_DUMP);
}

/* No state of the queue that a draw of the runtime's own, or one draw less, could not stand. */
static bool ml_state(NvnQueueHost *q)
{
    const NvnReplayState *const rs = &q->rs;
    return q == &g_nvn.queues[0] && rs->have_rt && (rs->have_qc & 7u) == 7u && rs->have_sc0 && !rs->unshown && !rs->rast_discard && !rs->render_off && !rs->fsp_stats && !rs->fold_n && !fg_pair(q) && !t3_inline_state(rs) &&
           !rs->gover[DkStage_Vertex] && !rs->gover[DkStage_Fragment] && rs->rast.polygonModeFront == DkPolygonMode_Fill && rs->rast.polygonModeBack == DkPolygonMode_Fill && ml_dumps();
}

/* As the X1 makes a byte of a colour: cut to 12 bits, to the nearest of 255, a half down (notes/lean/lights). -1: so near to a border that the card may see it on the other side. */
static int32_t ml_byte(double x)
{
    int32_t k[2];
    for (uint32_t i = 0; i < 2u; i++) {
        double y = x + (i ? 1.0 : -1.0) * (x * 4e-6 + 1e-9);
        y = y > 0.0 ? y < 1.0 ? y : 1.0 : 0.0;
        k[i] = (int32_t)floor(floor(y * 4096.0) * (255.0 / 4096.0) + 0.4999);
    }
    return k[0] == k[1] || (x == 1.0 && k[1] == 255) ? k[1] : -1;
}

/* --- the interface's quads ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- */

/* The vertices of such a strip (place, colour, coordinate: 48 bytes each), n of them, in the pixels of the target; the colours as they are. */
typedef struct {
    float v[8][12];
    float gamma; /* what the vertex shader puts its colours to the power of */
    uint64_t vb;
} MlQuad;

static bool ml_quad(const MlSeen *s, uint32_t n, const NvnTexHost *h, MlQuad *o)
{
    if (s->s[0]->key != ML_UI_VS || s->stream[0] != 48u || s->attr[0] != QC_ATTR_POS || s->attr[1] != QC_ATTR_COLOUR || s->attr[2] != 0x38801000u || s->vb[0][1] < n * 48u) {
        return false;
    }
    uint32_t first = 0;
    if (s->op == OP_DRAW) {
        const RecDraw *const r = s->draw;
        if (r->prim != DkPrimitive_TriangleStrip || r->count != n || r->instances != 1u || r->first) {
            return false;
        }
    } else {
        const RecDrawIdx *const r = s->draw;
        uint16_t ix[4];
        if (n != 4u || r->prim != DkPrimitive_TriangleStrip || r->type != DkIdxFormat_Uint16 || r->count != 4u || r->instances != 1u || r->base_vertex || !ml_bytes(r->ib, 8, ix) || ix[0] != 0 || ix[1] != 1 || ix[2] != 2 || ix[3] != 3) {
            return false;
        }
    }
    float m[5][4];
    o->vb = s->vb[0][0] + first * 48u;
    if (!ml_rows(s, 0, 0, 0, 5, &m[0][0]) || !ml_bytes(o->vb, n * 48u, o->v)) {
        return false;
    }
    const float pw = 2.0f / m[1][0], ph = -2.0f / m[2][1];
    if (!(pw >= 16.0f && pw < 16384.0f && ph >= 16.0f && ph < 16384.0f) || m[1][1] != 0.0f || m[1][3] != 0.0f || m[2][0] != 0.0f || m[2][3] != 0.0f || m[4][3] != 1.0f || fabsf(m[4][0] + 1.0f) > 1e-5f || fabsf(m[4][1] - 1.0f) > 1e-5f) {
        return false;
    }
    const float rw = floorf(pw + 0.5f), rh = floorf(ph + 0.5f);
    if (fabsf(pw - rw) > 1e-2f || fabsf(ph - rh) > 1e-2f) {
        return false;
    }
    for (uint32_t i = 0; i < n; i++) {
        float *const v = o->v[i];
        for (uint32_t k = 0; k < 10u; k++) {
            if (!__builtin_isfinite(v[k])) {
                return false;
            }
        }
        if (v[2] != 0.0f || v[3] != 1.0f) {
            return false;
        }
        o2n_tint(v + 4); /* (7.32) a mod's colours */
        v[0] = v[0] == rw ? (float)h->width : v[0] * (float)h->width / rw;
        v[1] = v[1] == rh ? (float)h->height : v[1] * (float)h->height / rh;
    }
    o->gamma = m[0][0];
    return true;
}

/* It covers the target; tex: its coordinate goes from corner to corner as well, and nothing tints it. */
static bool ml_covers(const MlQuad *a, const NvnTexHost *h, bool tex)
{
    const float w = (float)h->width, t = (float)h->height;
    uint32_t corners = 0;
    for (uint32_t i = 0; i < 4u; i++) {
        const float *const v = a->v[i];
        if ((v[0] != 0.0f && v[0] != w) || (v[1] != 0.0f && v[1] != t) || memcmp(v + 4, a->v[0] + 4, 16) || (tex && (v[4] != 1.0f || v[5] != 1.0f || v[6] != 1.0f || v[8] != (v[0] != 0.0f ? 1.0f : 0.0f) || v[9] != (v[1] != 0.0f ? 1.0f : 0.0f)))) {
            return false;
        }
        corners |= 1u << ((v[0] != 0.0f ? 1u : 0u) | (v[1] != 0.0f ? 2u : 0u));
    }
    return corners == 0xFu && (a->v[0][0] != a->v[3][0] && a->v[0][1] != a->v[3][1]); /* the strip's middle edge is a diagonal */
}

/* From the left edge to the right one, down the screen, each edge in one colour. */
static bool ml_bands(const MlQuad *a, uint32_t n, const NvnTexHost *h)
{
    for (uint32_t i = 0; i < n; i += 2u) {
        const float *const l = a->v[i], *const r = a->v[i + 1u];
        if (l[0] != 0.0f || r[0] != (float)h->width || l[1] != r[1] || memcmp(l + 4, r + 4, 16) || (i && l[1] < a->v[i - 1u][1])) {
            return false;
        }
    }
    return true;
}

/* y * k[0] + k[1] + x over 0: right of the diagonal of a quad from y0 to y1, x from 0 to 1 over the screen. */
static void ml_diagonal(float y0, float y1, float k[2])
{
    k[0] = k[1] = 0.0f;
    if (y1 > y0) {
        const double d = 1.0 / ((double)y1 - (double)y0);
        k[0] = (float)d;
        k[1] = (float)(-(double)y0 * d - 1.0);
    }
}

#define ML_RIP_TEX 496u /* where the four textures stand in the ripples' key: behind the quad and sixteen rows */
/* --- the water: eight draws in one ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ */

static struct {
    uint64_t skip_frame;
    uint32_t skip;            /* draws still to be left out, all seen when the first one was */
    uint64_t skip_key[8];
    const uint8_t *next;      /* the record behind the draw that is replayed */
    const void *draw;         /* that draw */
    uint32_t op;
    bool shut;                /* the scene now drawn beside the main view is read by nobody but in its first colour */
    uint64_t shut_frame;
    uint32_t shut_rt;         /* its first colour */
    uint32_t shut_shot;       /* which of the frame's pictures: two of one size are drawn in the same targets */
    uint32_t shut_why, shut_sub; /* the answer, and the submit it was given in: a list that ended in front of the picture's last draw (gpu_cut) is asked again in the next piece */
    uint32_t clr_tex;         /* the first target of the last colour clear that left nothing but 0 in it, */
    uint64_t clr_at;          /* and the draws up to then */
    uint32_t black;           /* a half-size picture left out behind such a clear: black all over */
    uint64_t black_frame;
    struct {
        uint32_t w[34];       /* what the last histogram was made of and where it lies */
        uint64_t frame;
        uint32_t run;
    } his;
    struct {
        uint32_t w[8];        /* the picture in two colours: target, source, their gens, the shader's numbers */
        uint64_t left, frame; /* the present in which its clear was left out; the last one it stood in; + 1 */
        uint32_t run;
    } paper;
    bool paper_out;           /* the draw that goes out now makes it: from its end on it is watched */
    struct {
        uint8_t key[688];     /* everything the ripples are made of */
        uint64_t made, seen;  /* the presents the picture was made in, and the key last seen in; + 1 */
        bool ok;
    } rip;
} g_ml;

/* From behind the draw that is replayed. */
static Ahead ml_ahead(void)
{
    const bool on = g_walk_next != NULL; /* else this stretch is a copy, and what follows it is not told: it ends there */
    return (Ahead){.c = g_ml.next, .end = g_walk_end, .e = g_walk_next, .list = on ? g_sub_i : g_sub_n};
}

static uint32_t ml_no(uint32_t part, uint32_t why)
{
    g_o2n_ml_no[part][why]++;
    return why;
}

static bool ml_back_run(NvnQueueHost *q, const O2nMenuBackIn *in)
{
    NvnGuard g;
    if (GUARD_TRY(&g)) {
        guard_log("gpu_menu_lean's pass");
        g_o2n_ml_on &= ~ML_BACK;
        g_ml_live &= ~ML_BACK;
        O2N_ERR("NVN: gpu_menu_lean: the water behind the menu's pages is the game's eight draws again after that error");
        return false;
    }
    const bool ran = o2n_menu_back_record(q->cb, in);
    GUARD_END(&g);
    return ran;
}

/* A plain quad over the water (OP_DRAW, FDefaultPS, blended by its alpha with the target's alpha kept): are the next seven the ones that always follow? Then all are done here. */
static __attribute__((noinline)) bool ml_back(NvnQueueHost *q)
{
    static const struct {
        uint64_t ps;
        uint32_t blend;
        uint8_t n;
    } k_is[8] = {{ML_FILL_PS, 0x02048C29u, 4}, {ML_GLOW_PS, 0x02148429u, 4}, {ML_GLOW_PS, 0x02148429u, 4}, {ML_FILL_PS, 0x01048249u, 4}, {ML_FILL_PS, 0x01048429u, 8}, {ML_FILL_PS, 0x01048409u, 4}, {ML_TEX_PS, 0x01048A31u, 4}, {ML_TEX_PS, 0x01048A31u, 4}};
    NvnReplayState *const rs = &q->rs;
    static MlSeen s;
    static MlQuad a, m, b;
    static O2nMenuBackIn in;
    ml_now(rs, &s);
    s.draw = g_ml.draw;
    s.op = OP_DRAW;
    const NvnTexHost *const h = ml_target(&s.rt);
    g_o2n_ml_step = 1;
    if (!h || window_tex(s.rt.color[0].tex)) {
        ml_no(MLP_BACK, MLW_PICTURE);
        return false;
    }
    if (!ml_state(q) || rs->rast.cullMode != DkFace_None) {
        ml_no(MLP_BACK, MLW_STATE);
        return false;
    }
    const uint32_t water = s.rt.color[0].tex, rast = s.rast & 0x1FFFFu;
    Ahead at = ml_ahead();
    uint32_t glow[2] = {0, 0}, last = 0;
    RecTarget to[2]; /* the two copies' */
    memset(&in, 0, sizeof(in));
    in.vs = &s.s[0]->shader;
    for (uint32_t i = 0; i < 8u; i++) {
        g_o2n_ml_step = i + 1u;
        if (i && !ml_next(&at, &s, false)) {
            ml_no(MLP_BACK, MLW_LIST);
            return false;
        }
        const NvnTexHost *const t = ml_target(&s.rt);
        if (!s.s[0] || !s.s[1] || s.s[1]->key != k_is[i].ps || (s.rast & 0x1FFFFu) != rast) {
            ml_no(MLP_BACK, MLW_LIST);
            return false;
        }
        const uint32_t slot = s.rt.color[0].tex;
        if (!t || t->width != h->width || t->height != h->height || (i < 6u ? slot != water : i == 6u ? slot != glow[0] : slot != last) || window_tex(slot)) {
            ml_no(MLP_BACK, MLW_PICTURE);
            return false;
        }
        if (!ml_whole(&s, t, k_is[i].blend, 0xFu)) {
            ml_no(MLP_BACK, MLW_STATE);
            return false;
        }
        MlQuad *const w = i == 0u ? &a : i == 4u ? &b : &m;
        const bool band = i == 3u || i == 4u, tex = i == 1u || i == 2u || i >= 6u;
        if (!ml_quad(&s, k_is[i].n, t, w) || !(w->gamma > 0.01f && w->gamma < 100.0f) || !(band ? ml_bands(w, k_is[i].n, t) : ml_covers(w, t, tex))) {
            ml_no(MLP_BACK, MLW_SHAPE);
            return false;
        }
        float c[2][4] = {{0.0f}};
        if (!ml_rows(&s, 1, 0, 0, i >= 6u ? 2u : 1u, &c[0][0])) {
            ml_no(MLP_BACK, MLW_NUMBERS);
            return false;
        }
        /* The pixel shaders' numbers: the plain one's is a power; a glow goes as it is, with its alpha wherever it is not black; a copy as it is, its alpha the picture's own. */
        if ((i == 0u || band) ? !(c[0][0] > 0.01f && c[0][0] < 100.0f) : i <= 2u ? c[0][0] != 1.0f || c[0][1] != 0.0f : i >= 6u && (c[0][0] != 1.0f || c[0][1] != 1.0f || c[0][2] != 0.0f || c[0][3] != 1.0f || c[1][0] != 0.0f)) {
            ml_no(MLP_BACK, MLW_NUMBERS);
            return false;
        }
        if (tex) {
            const uint32_t from = ml_slot(ml_handle(&s, 1, 0));
            const NvnTexHost *const f = from ? nvn_tex_host(from) : NULL;
            const bool known = i <= 2u ? from != water && from != glow[0] : i == 6u ? from != water && from != glow[0] && from != glow[1] : from == water;
            if (!f || f->width != h->width || f->height != h->height || (f->format != 0x25u && f->format != 0x9Au) || !known || (i >= 6u && w->v[0][7] != 1.0f)) {
                ml_no(MLP_BACK, MLW_PICTURE);
                return false;
            }
            if (i <= 2u) {
                glow[i - 1u] = from;
                const int32_t k = ml_byte((double)w->v[0][7]);
                if (k < 0) {
                    ml_no(MLP_BACK, MLW_ROUND);
                    return false;
                }
                in.num[1][i - 1u] = (float)k;
            } else {
                last = i == 6u ? from : last;
                to[i - 6u] = s.rt.color[0];
            }
        } else if (i == 0u) {
            const int32_t alpha = ml_byte((double)w->v[0][7]);
            for (uint32_t k = 0; k < 3u; k++) {
                const int32_t v = ml_byte(pow(pow(fabs((double)w->v[0][4u + k]), (double)w->gamma), (double)c[0][0]));
                if (v < 0 || alpha < 0) {
                    ml_no(MLP_BACK, MLW_ROUND);
                    return false;
                }
                in.num[0][k] = (float)((double)v * (double)alpha / 255.0);
            }
            in.num[0][3] = 255.0f - (float)alpha;
        } else if (band) {
            const uint32_t k = i - 3u;
            in.count[k] = k_is[i].n;
            in.vb[k] = (DkBufExtents){w->vb, k_is[i].n * 48u};
            in.vsu[k] = (DkBufExtents){s.ubo[0][0][0], (uint32_t)(s.ubo[0][0][1] > 0x10000u ? 0x10000u : s.ubo[0][0][1])};
            in.fsu[k] = (DkBufExtents){s.ubo[1][0][0], (uint32_t)(s.ubo[1][0][1] > 0x10000u ? 0x10000u : s.ubo[1][0][1])};
            if (((in.vsu[k].addr | in.fsu[k].addr) & (DK_UNIFORM_BUF_ALIGNMENT - 1u)) || !in.vsu[k].size || !in.fsu[k].size) {
                ml_no(MLP_BACK, MLW_NUMBERS);
                return false;
            }
            if (!k) {
                ml_diagonal(w->v[0][1], w->v[2][1], &in.num[2][0]);
            } else {
                ml_diagonal(w->v[0][1], w->v[2][1], &in.num[2][2]);
                ml_diagonal(w->v[2][1], w->v[4][1], &in.num[3][0]);
                ml_diagonal(w->v[4][1], w->v[6][1], &in.num[3][2]);
                in.num[1][3] = w->v[2][1];
                in.num[4][0] = w->v[4][1];
            }
        }
        g_ml.skip_key[i] = k_is[i].ps;
    }
    in.num[1][2] = 1.0f / (float)h->width;
    in.w = h->width;
    in.h = h->height;
    const uint32_t under = k_is[6].blend;
    memcpy(&in.under, &under, sizeof(in.under));
    RecTarget g2;
    memset(&g2, 0, sizeof(g2));
    g2.tex = glow[1];
    if (last == glow[0] || last == water || to[0].tex != glow[0] || to[1].tex != last || !target_view(&rs->last_rt.color[0], &in.water) || !target_view(&to[0], &in.glow1) || !target_view(&to[1], &in.last) || !target_view(&g2, &in.glow2)) {
        ml_no(MLP_BACK, MLW_PICTURE);
        return false;
    }
    if (!o2n_menu_back_can(in.w, in.h)) {
        ml_no(MLP_BACK, MLW_SHADER);
        return false;
    }
    compute_order(q);
    own_begin(q);
    const uint32_t vis = ddv_before(q, q->cb, OP_DRAW); /* a running dump's samples and time (ML_DUMP) */
    const bool ran = ml_back_run(q, &in);
    ddv_after(q->cb, vis);
    if (rs->vb_addr[0]) {
        const DkBufExtents x = {rs->vb_addr[0], rs->vb_size[0]};
        dkCmdBufBindVtxBuffers(q->cb, 0, &x, 1);
    }
    if (rs->blend_known >> 2 & 1u) {
        DkBlendState w;
        memcpy(&w, &rs->blend_word[2], 4);
        bind_blend(q->cb, 2, &w);
    }
    own_end(q);
    if (!ran) {
        ml_no(MLP_BACK, MLW_SHADER);
        return false;
    }
    for (uint32_t i = 0; rs->as_live && i < 3u; i++) { /* gpu_alpha_scissor: the alpha there is not what a clear left */
        const NvnTexHost *const t = nvn_tex_host(i == 0u ? water : i == 1u ? last : glow[0]);
        asc_drop_range(rs, t->gpu, t->gpu + t->bytes, 0, 0, ASC_WHY_SHAPE);
    }
    lk_wrote_over(rs->lk_rt_over);
    g_o2n_ml_step = 0;
    g_ml.skip = 7;
    g_ml.skip_frame = g_presents_seen + 1u;
    g_o2n_ml_n[MLN_BACK]++;
    return true;
}

/* --- the picture taken of the hero --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- */

volatile uint32_t g_o2n_ml_met[6]; /* the last reader met ahead: why (1 a program not loaded, 2 bound another way, 3 not in its table, 4 an id nobody knows, 5 it reads one of them, 6 another stage), the stage, the binding, the handle or slot, the key's two halves */
static bool ml_met(uint32_t why, uint32_t st, uint32_t binding, uint32_t what, uint64_t key)
{
    const uint32_t w[6] = {why, st, binding, what, (uint32_t)(key >> 32), (uint32_t)key};
    for (uint32_t i = 0; i < 6u; i++) {
        g_o2n_ml_met[i] = w[i];
    }
    return true;
}

/* A handle nobody registered, on the first queue: an entry the game left empty, or a buffer of texels: its descriptor says so. */
static bool ml_no_picture(uint32_t id)
{
    const NvnReplayState *const rs = &g_nvn.queues[0].rs;
    uint32_t w[8];
    return !id || (rs->tex_pool[0] && id < rs->tex_pool[1] && ml_bytes(rs->tex_pool[0] + id * 32u, 32, w) && !(w[2] >> 21 & 7u));
}

/* Does the draw read one of these textures, or something that cannot be told? */
static bool ml_reads(const MlSeen *s, const uint32_t *slot, uint32_t n)
{
    for (uint32_t st = 0; st < 2u; st++) {
        const NvnShader *const x = s->s[st];
        if (!x) {
            if (s->odd[st]) {
                return ml_met(1, st, 0, 0, 0);
            }
            continue; /* no pixel shader: depth alone */
        }
        if (x->ntex || x->nimg) {
            return ml_met(2, st, 0, 0, x->key); /* bound another way */
        }
        for (uint32_t k = 0; k < x->nc2tex; k++) {
            const uint32_t hd = ml_tex(s, st, &x->c2tex[k]);
            if (!(x->c2tex[k].kind & O2N_PACK_C2_SRV) || (x->c2tex[k].kind & O2N_PACK_C2_AS_IMAGE) || !s->table[st]) {
                return ml_met(3, st, x->c2tex[k].binding, hd, x->key); /* not told by its table */
            }
            const NvnRegEntry *const e = (hd & 0xFFFFFu) ? nvn_reg_find(false, hd & 0xFFFFFu) : NULL;
            if (!e) {
                if (!ml_no_picture(hd & 0xFFFFFu)) {
                    return ml_met(4, st, x->c2tex[k].binding, hd, x->key);
                }
                continue;
            }
            const NvnTexHost *const t = nvn_tex_host(e->slot);
            for (uint32_t i = 0; i < n; i++) {
                const NvnTexHost *const o = slot[i] ? nvn_tex_host(slot[i]) : NULL;
                if (o && (e->slot == slot[i] || !t || (t->gpu < o->gpu + o->bytes && o->gpu < t->gpu + t->bytes))) {
                    return ml_met(5, st, x->c2tex[k].binding, e->slot, x->key);
                }
            }
        }
    }
    const bool plain = s->others == 1u << NVN_STAGE_GEOMETRY && s->gs && !s->gs->nc2tex && !s->gs->ntex && !s->gs->nimg; /* it reads no texture: the grading table's */
    return s->others && !plain && ml_met(6, 0, 0, s->others, 0);
}

/* From here to the draw that ends the picture (FSceneCapturePS, or a Persona's), in this stretch of the list: does anybody read these? */
static uint32_t ml_unread(const uint32_t *slot, uint32_t n)
{
    static MlSeen s;
    Ahead at = ml_ahead();
    ml_now(&g_nvn.queues[0].rs, &s);
    for (uint32_t i = 0; i < 160u; i++) {
        if (!ml_next(&at, &s, true)) {
            return MLW_LIST;
        }
        if (ml_reads(&s, slot, n)) {
            return MLW_PICTURE;
        }
        if (s.s[1] && us_class((NvnShader *)(uintptr_t)s.s[1]) == US_END) {
            return MLW_COUNT; /* nobody */
        }
    }
    return MLW_LIST;
}

/* A draw into a picture's scene: are its surfaces shut? Asked at the scene's first draw. */
static void ml_scene(const NvnReplayState *rs)
{
    const RecRenderTargets *const t = &rs->last_rt;
    if (g_ml.shut_frame == g_presents_seen + 1u && g_ml.shut_rt == t->color[0].tex && g_ml.shut_shot == g_us.n && (g_ml.shut_why != MLW_LIST || g_ml.shut_sub == g_sub_no)) {
        return;
    }
    g_ml.shut_shot = g_us.n;
    g_ml.shut_sub = g_sub_no;
    g_ml.shut_frame = g_presents_seen + 1u;
    g_ml.shut_rt = t->color[0].tex;
    g_ml.shut = false;
    uint32_t slot[7], n = 0;
    for (uint32_t i = 1; i < t->ncolor && i < 8u; i++) {
        if (t->color[i].tex) {
            slot[n++] = t->color[i].tex;
        }
    }
    const uint32_t w = n ? ml_unread(slot, n) : MLW_PICTURE;
    g_ml.shut = w == MLW_COUNT;
    g_ml.shut_why = w;
    if (!g_ml.shut) {
        ml_no(MLP_GBUF, w);
    } else {
        g_o2n_ml_n[MLN_GBUF]++;
    }
}

/* fsp_plan: colour targets 1 and on closed for this draw? */
static bool ml_shut(const NvnQueueHost *q)
{
    const NvnReplayState *const rs = &q->rs;
    return (g_ml_live & ML_GBUF) && q == &g_nvn.queues[0] && g_us.shot && g_ml.shut && g_ml.shut_shot == g_us.n && g_ml.shut_frame == g_presents_seen + 1u && rs->last_rt.ncolor >= 4u && rs->last_rt.color[0].tex == g_ml.shut_rt && (rs->have_qc & 4u) && ml_dumps();
}

/* FDownsamplePS while a picture is taken: its half-size picture is for the bloom and the exposure's histogram, which such a picture mostly has neither of. */
static bool ml_half(NvnQueueHost *q)
{
    const NvnReplayState *const rs = &q->rs;
    const RecRenderTargets *const t = &rs->last_rt;
    if (t->ncolor != 1u || t->depth.tex || !t->color[0].tex || window_tex(t->color[0].tex) || !ml_state(q)) {
        ml_no(MLP_HALF, MLW_STATE);
        return false;
    }
    const uint32_t slot = t->color[0].tex, w = ml_unread(&slot, 1);
    if (w != MLW_COUNT) {
        ml_no(MLP_HALF, w);
        return false;
    }
    g_o2n_ml_n[MLN_HALF]++;
    return true;
}

/* --- what stands still: gpu_lut_keep's watch over memory (lk_*) has three places more for it --------------------------------------------------------------------------------------------------------------------------------------------- */

enum { ML_AT_HIS = LK_TABLES, ML_AT_PAPER, ML_AT_PHOTO };
#define ML_REFRESH 120u /* as LK_REFRESH: made anew after so many frames whatever is known */

static bool ml_watch(uint32_t at, const NvnTexHost *t)
{
    g_lk_t[at].tex = 0;
    g_lk_t[at].lo = t->gpu;
    g_lk_t[at].hi = t->gpu + t->bytes;
    g_lk_t[at].valid = t->gpu && t->bytes;
    return g_lk_t[at].valid;
}

static bool ml_stands(uint32_t at, const NvnTexHost *t)
{
    return g_lk_t[at].valid && g_lk_t[at].lo == t->gpu && g_lk_t[at].hi == t->gpu + t->bytes;
}

static bool ml_first(const RecTarget *t) /* the texture's first level and layer */
{
    return !((t->view.set & NVN_VIEW_LEVELS) && t->view.base_level) && !((t->view.set & NVN_VIEW_LAYERS) && t->view.min_layer);
}

/* A compute shader's images over something that is watched. ours: the histogram's, which asks for itself (lk_op has it false). */
static void ml_stored(const NvnReplayState *rs, const NvnShader *cs, bool ours)
{
    uint32_t any = 0;
    for (uint32_t i = LK_TABLES; i < LK_PLACES; i++) {
        any |= (uint32_t)g_lk_t[i].valid << i;
    }
    if ((!any && !g_ml.rip.ok) || (!ours && cs->key == ML_HIST_CS && (g_ml_live & ML_VEIL) && rs == &g_nvn.queues[0].rs)) {
        return;
    }
    if (cs->nimg) {
        lk_wrote_over(any); /* bound another way */
    }
    for (uint32_t k = 0; k < cs->nc2tex; k++) {
        const uint32_t hd = (cs->c2tex[k].kind & O2N_PACK_C2_AS_IMAGE) ? c2tex_handle(rs, NVN_STAGE_COMPUTE, &cs->c2tex[k]) & 0xFFFFFu : 0u;
        const NvnRegEntry *const e = hd ? nvn_reg_find_image(hd) : NULL;
        if (e) {
            lk_wrote_tex(e->slot);
        } else if (hd && !ml_no_picture(hd)) {
            lk_wrote_over(any);
        }
    }
}

/* A copy into this texture, or a clear of it: is it one the ripples are made of (the game's streaming)? Then they are made again. */
static void ml_copied(uint32_t slot)
{
    for (uint32_t i = 0; g_ml.rip.ok && i < 4u; i++) {
        uint32_t s;
        memcpy(&s, g_ml.rip.key + ML_RIP_TEX + 12u * i + 4u, 4);
        g_ml.rip.ok = s != slot;
    }
}

/* OP_CLEAR_COLOR, before it is done. */
static void ml_clear(NvnQueueHost *q, const RecClearColor *r)
{
    const NvnReplayState *const rs = &q->rs;
    const NvnTexHost *const h = r->index == 0u && rs->have_rt && rs->last_rt.color[0].tex ? nvn_tex_host(rs->last_rt.color[0].tex) : NULL;
    if (r->index) {
        return;
    }
    g_ml.clr_tex = 0;
    if (g_ml.black && rs->have_rt && rs->last_rt.color[0].tex == g_ml.black && (r->rgba[0] | r->rgba[1] | r->rgba[2] | r->rgba[3])) {
        g_ml.black = 0;
    }
    if (h && ml_first(&rs->last_rt.color[0]) && (r->mask & 0xFu) == 0xFu && !(r->rgba[0] | r->rgba[1] | r->rgba[2] | r->rgba[3]) && (!rs->have_sc0 || (!rs->sc0.x && !rs->sc0.y && rs->sc0.width >= h->width && rs->sc0.height >= h->height))) {
        g_ml.clr_tex = rs->last_rt.color[0].tex;
        g_ml.clr_at = q->draws;
    }
}

/* FDownsamplePS while the hidden view's own passes are left out (us_draw): the mean of four texels of a picture with nothing in it (or of the half of such a picture), into a target that has just been cleared to 0. */
static bool ml_black(NvnQueueHost *q)
{
    const NvnReplayState *const rs = &q->rs;
    const uint32_t slot = rs->last_rt.color[0].tex;
    if (rs->last_rt.ncolor != 1u || rs->last_rt.depth.tex || !slot || g_ml.clr_tex != slot || g_ml.clr_at != q->draws || rs->cond_mode || !ml_first(&rs->last_rt.color[0]) || !ml_dumps()) {
        return false;
    }
    if (g_ml.black_frame != g_presents_seen + 1u) {
        g_ml.black_frame = g_presents_seen + 1u;
        g_ml.black = slot; /* the first one: what the histogram reads */
    }
    g_o2n_ml_n[MLN_BLACK]++;
    return true;
}

/* The exposure's histogram of that black picture: with the numbers and the place of the last one it is there already. to: it goes out, and is watched from then on. */
static bool ml_his_there(NvnQueueHost *q, const NvnShader *cs, const uint32_t *groups, const NvnTexHost **to)
{
    const NvnReplayState *const rs = &q->rs;
    if (!g_lk_mode || g_ml.black_frame != g_presents_seen + 1u || !g_ml.black || rs->cond_mode) {
        return false;
    }
    uint32_t w[34] = {0}, n = 0;
    const NvnTexHost *out = NULL;
    bool good = false;
    for (uint32_t k = 0; k < cs->nc2tex; k++) {
        const NvnC2Tex *const t = &cs->c2tex[k];
        const bool image = (t->kind & O2N_PACK_C2_AS_IMAGE) != 0;
        const uint32_t hd = c2tex_handle(rs, NVN_STAGE_COMPUTE, t) & 0xFFFFFu;
        const NvnRegEntry *const e = !hd ? NULL : image ? nvn_reg_find_image(hd) : nvn_reg_find(false, hd);
        const NvnTexHost *const x = e ? nvn_tex_host(e->slot) : NULL;
        if (!x || n >= 6u || (image && out)) {
            return false;
        }
        w[n++] = e->slot;
        w[n++] = x->gen;
        out = image ? x : out;
        good |= !image && t->binding == 0u && e->slot == g_ml.black;
    }
    if (n != 6u || !out || !good || rs->ubo[NVN_STAGE_COMPUTE][0][1] < 64u || !ml_bytes(rs->ubo[NVN_STAGE_COMPUTE][0][0], 64, w + 6) || rs->ubo[NVN_STAGE_COMPUTE][1][1] < 136u * 16u || !ml_bytes(rs->ubo[NVN_STAGE_COMPUTE][1][0] + 135u * 16u, 16, w + 22)) {
        return false;
    }
    memcpy(w + 26, groups, 12);
    w[29] = g_ml.black;
    const uint64_t now = g_presents_seen + 1u;
    const bool same = !memcmp(w, g_ml.his.w, sizeof(w)) && g_ml.his.frame + 1u == now && ml_stands(ML_AT_HIS, out) && g_ml.his.run < ML_REFRESH;
    memcpy(g_ml.his.w, w, sizeof(w));
    g_ml.his.frame = now;
    g_ml.his.run = same ? g_ml.his.run + 1u : 0u;
    if (!same) {
        *to = out;
        return false;
    }
    g_o2n_ml_n[MLN_HISTOGRAM]++;
    return true;
}

/* OP_DISPATCH on the first queue: true where it is left out. A histogram that goes out, whatever it is made of (a picture taken beside the main view may have one, in the same texture), ends what stood in its place. */
static bool ml_histogram(NvnQueueHost *q, const NvnShader *cs, const uint32_t *groups)
{
    const NvnTexHost *out = NULL;
    if (cs->key != ML_HIST_CS) {
        return false;
    }
    if (ml_his_there(q, cs, groups, &out)) {
        return true;
    }
    ml_stored(&q->rs, cs, true);
    if (out && ml_watch(ML_AT_HIS, out) && q->rs.have_rt) {
        q->rs.lk_rt_over = lk_rt_over(&q->rs.last_rt);
    }
    return false;
}

/* The menu's paper (FStandard2DPS over the whole target, a picture as large as it, not mixed with anything): its target, its source, its numbers. */
static bool ml_paper_is(const MlSeen *s, uint32_t w[8])
{
    static MlQuad a;
    const NvnTexHost *const h = ml_target(&s->rt);
    float c[4];
    if (!s->s[0] || !s->s[1] || s->s[1]->key != ML_PAPER_PS || !h || window_tex(s->rt.color[0].tex) || !ml_whole(s, h, ~0u, 0xFu) || !ml_quad(s, 4, h, &a) || !ml_covers(&a, h, true) || a.v[0][7] != 1.0f || !ml_rows(s, 1, 0, 0, 1, c)) {
        return false;
    }
    const uint32_t from = ml_slot(ml_handle(s, 1, 0));
    const NvnTexHost *const f = from ? nvn_tex_host(from) : NULL;
    if (!f || from == s->rt.color[0].tex || f->width != h->width || f->height != h->height || (f->format != 0x25u && f->format != 0x9Au)) {
        return false;
    }
    w[0] = s->rt.color[0].tex;
    w[1] = h->gen;
    w[2] = from;
    w[3] = f->gen;
    memcpy(w + 4, c, 16);
    return true;
}

/* A plain quad of nothing over a target of 8 bits, not mixed: the clear in front of the paper? Is the paper the next thing that is done with that target, and does it stand? Then neither is needed. */
static __attribute__((noinline)) bool ml_paper_clear(NvnQueueHost *q)
{
    const NvnReplayState *const rs = &q->rs;
    static MlSeen s;
    uint32_t w[8];
    const uint32_t slot = rs->last_rt.color[0].tex;
    const NvnTexHost *const h = nvn_tex_host(slot), *const f = nvn_tex_host(g_ml.paper.w[2]);
    if (slot != g_ml.paper.w[0] || !h || h->gen != g_ml.paper.w[1] || !f || f->gen != g_ml.paper.w[3] || !g_lk_mode) {
        return false; /* another target */
    }
    if (g_ml.paper.frame + 1u != g_presents_seen + 1u || !ml_stands(ML_AT_PAPER, h) || !ml_stands(ML_AT_PHOTO, f) || g_ml.paper.run >= ML_REFRESH) {
        ml_no(MLP_PAPER, MLW_FIRST);
        return false;
    }
    if (!ml_state(q)) {
        ml_no(MLP_PAPER, MLW_STATE);
        return false;
    }
    Ahead at = ml_ahead();
    ml_now(rs, &s);
    for (uint32_t i = 0; i < 400u; i++) {
        if (!ml_next(&at, &s, true)) {
            ml_no(MLP_PAPER, MLW_LIST);
            return false;
        }
        bool into = false;
        for (uint32_t k = 0; k < s.rt.ncolor && k < 8u; k++) {
            into |= s.rt.color[k].tex == slot || s.rt.color[k].tex == g_ml.paper.w[2];
        }
        if (into) {
            if (!ml_paper_is(&s, w) || memcmp(w, g_ml.paper.w, sizeof(w))) {
                ml_no(MLP_PAPER, MLW_NUMBERS);
                return false;
            }
            g_ml.paper.left = g_presents_seen + 1u;
            return true;
        }
        if (ml_reads(&s, &slot, 1)) {
            ml_no(MLP_PAPER, MLW_PICTURE);
            return false;
        }
    }
    ml_no(MLP_PAPER, MLW_LIST);
    return false;
}

/* The paper itself. */
static __attribute__((noinline)) bool ml_paper(NvnQueueHost *q)
{
    static MlSeen s;
    uint32_t w[8];
    const uint64_t now = g_presents_seen + 1u;
    ml_now(&q->rs, &s);
    s.draw = g_ml.draw;
    s.op = g_ml.op;
    if (!g_lk_mode || !ml_paper_is(&s, w)) {
        ml_no(MLP_PAPER, MLW_SHAPE);
        return false;
    }
    const bool seen = g_ml.paper.left == now; /* the list was read ahead up to this draw, and it is the one that was seen */
    const NvnTexHost *const h = nvn_tex_host(w[0]), *const f = nvn_tex_host(w[2]);
    g_ml.paper.left = 0; /* one draw a clear */
    if (seen && (memcmp(w, g_ml.paper.w, sizeof(w)) || !ml_stands(ML_AT_PAPER, h) || !ml_stands(ML_AT_PHOTO, f))) {
        ml_no(MLP_PAPER, MLW_PICTURE); /* something wrote it on the way (a clear is no draw): it covers all of its target, so it goes out without the quad that was in front of it */
    } else if (seen) {
        g_ml.paper.frame = now;
        g_ml.paper.run++;
        g_o2n_ml_n[MLN_PAPER]++;
        return true;
    }
    memcpy(g_ml.paper.w, w, sizeof(w)); /* it goes out: this is what the target will hold */
    g_ml.paper.frame = now;
    g_ml.paper.run = 0;
    g_ml.paper_out = ml_state(q);
    return false;
}

/* --- shaders in place of the game's --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- */

volatile uint32_t g_o2n_ml_tile; /* the last such quad that was not as it should be: which of ml_tile's questions, from 1 on */
static bool ml_tile_no(uint32_t k)
{
    g_o2n_ml_tile = k;
    return false;
}

/* A quad of the engine's canvas (two triangles, six indices, through a material): its corners in the target's pixels cover it, and everything the interpolation across it is made of goes into key (240 bytes). view: the pixel buffer slot of the
   vertex shader's View, vf: of its vertex factory's. As pt_read has it. */
static bool ml_tile(const NvnReplayState *rs, const MlSeen *s, uint32_t view, uint32_t vf, uint8_t key[240])
{
    const RecDrawIdx *const r = s->draw;
    float at[4][3], obj[4][4], clip[4][4], move[4], fac[4];
    uint16_t ix[6];
    uint32_t id = 0, w[8];
    uint8_t uv[16];
    if (s->op != OP_DRAW_IDX || r->prim != DkPrimitive_Triangles || r->type != DkIdxFormat_Uint16 || r->count != 6u || r->instances != 1u || r->base_vertex || !s->attr13) {
        return ml_tile_no(1);
    }
    const uint32_t a = s->attr[0], b = s->attr13;
    if (VA_BUF(a) != 0u || VA_FIXED(a) || VA_OFF(a) || VA_SIZE(a) != DkVtxAttribSize_3x32 || VA_TYPE(a) != DkVtxAttribType_Float || s->stream[0] != 12u || s->stream[1] || VA_BUF(b) != 1u || VA_FIXED(b) ||
        VA_SIZE(b) != DkVtxAttribSize_1x32 || s->stream[2] != 4u || s->stream[3] != 1u || s->vb[0][1] < 48u || s->vb[1][1] < VA_OFF(b) + (uint64_t)r->base_instance * 4u + 4u) {
        return ml_tile_no(2);
    }
    if (!ml_bytes(s->vb[0][0], 48, at) || !ml_bytes(r->ib, 12, ix) || !ml_bytes(s->vb[1][0] + VA_OFF(b) + (uint64_t)r->base_instance * 4u, 4, &id) || !ml_rows(s, 0, view, 0, 4, &clip[0][0]) || !ml_rows(s, 0, view, 70, 1, move) ||
        !ml_rows(s, 0, vf, 0, 1, fac)) {
        return ml_tile_no(3);
    }
    /* the coordinates: a texel buffer of two half floats a texel, by its descriptor */
    const uint32_t hd = ml_handle(s, 0, 1u) & 0xFFFFFu;
    if (!hd || !rs->tex_pool[0] || hd >= rs->tex_pool[1] || !ml_bytes(rs->tex_pool[0] + hd * 32u, 32, w) || (w[2] >> 21 & 7u) != 0u || (w[0] & 0x1FFFu) != (0x0Cu | 7u << 7 | 7u << 10) || ((w[3] & 0xFFFFu) << 16 | (w[4] & 0xFFFFu)) < 3u ||
        !ml_bytes(w[1] | (uint64_t)(w[2] & 0xFFFFu) << 32, 16, uv)) {
        return ml_tile_no(4);
    }
    /* the object's place: the vertex shader's storage buffer 0, by its table */
    uint32_t off = ~0u;
    for (uint32_t k = 0; k < s->s[0]->nsbuf; k++) {
        const uint32_t slot = s->s[0]->sbuf[k].slot;
        off = s->s[0]->sbuf[k].binding == 0u && slot != O2N_SBUF_NONE && (slot & O2N_PACK_SBUF_SRV) ? (slot & 0x7Fu) * 16u : off;
    }
    uint64_t buf[2];
    if (off == ~0u || !s->table[0] || off + 16u > s->table_n[0]) {
        return ml_tile_no(5);
    }
    memcpy(buf, s->table[0] + off, 16);
    if (!buf[0] || buf[1] > 0x300u /* more than one object: the engine's scene buffer, which the GPU writes: what the CPU sees of it is a frame or two old (portrait) */ || (uint64_t)id * 0x250u + 64u > buf[1] || !ml_bytes(srv_buf_gpu(buf[0], buf[1]) + (uint64_t)id * 0x250u, 64, obj)) {
        return ml_tile_no(6);
    }
    /* the four corners */
    const float vw = s->vp.width, vh = s->vp.height;
    float px[4][2], ndc[4][2];
    for (uint32_t i = 0; i < 4u; i++) {
        float p[3], c[4];
        for (uint32_t k = 0; k < 3u; k++) {
            p[k] = at[i][0] * obj[0][k] + at[i][1] * obj[1][k] + at[i][2] * obj[2][k] + obj[3][k] + move[k];
        }
        for (uint32_t k = 0; k < 4u; k++) {
            c[k] = p[0] * clip[0][k] + p[1] * clip[1][k] + p[2] * clip[2][k] + clip[3][k];
        }
        if (!(fabsf(c[3] - 1.0f) < 1e-6f) || !(c[2] >= 0.0f && c[2] <= 1.0f)) {
            return ml_tile_no(7);
        }
        ndc[i][0] = c[0];
        ndc[i][1] = c[1];
        px[i][0] = (c[0] * 0.5f + 0.5f) * vw;
        px[i][1] = (c[1] * 0.5f + 0.5f) * vh;
    }
    /* two triangles over one diagonal, and a box that reaches past every pixel's middle */
    uint32_t used = 0;
    for (uint32_t i = 0; i < 6u; i++) {
        if (ix[i] > 3u) {
            return ml_tile_no(8);
        }
        used |= 1u << ix[i];
    }
    float x0 = px[0][0], x1 = x0, y0 = px[0][1], y1 = y0;
    for (uint32_t i = 1; i < 4u; i++) {
        x0 = fminf(x0, px[i][0]);
        x1 = fmaxf(x1, px[i][0]);
        y0 = fminf(y0, px[i][1]);
        y1 = fmaxf(y1, px[i][1]);
    }
    uint32_t corners = 0;
    for (uint32_t i = 0; i < 4u; i++) {
        const bool r_ = px[i][0] == x1, b_ = px[i][1] == y1;
        if ((!r_ && px[i][0] != x0) || (!b_ && px[i][1] != y0)) {
            return ml_tile_no(9);
        }
        corners |= 1u << ((r_ ? 1u : 0u) | (b_ ? 2u : 0u));
    }
    const uint32_t one = ix[0] ^ ix[1] ^ ix[2], two = ix[3] ^ ix[4] ^ ix[5]; /* the corner each triangle leaves out: 0 ^ 1 ^ 2 ^ 3 is 0, so the three it has make the fourth */
    if (used != 0xFu || corners != 0xFu || one == two || (px[one][0] == px[two][0]) || (px[one][1] == px[two][1]) || x0 > 0.25f || y0 > 0.25f || x1 < vw - 0.25f || y1 < vh - 0.25f) {
        return ml_tile_no(10);
    }
    /* Is it seen from the front? The canvas goes out with its backs culled, a front running against the clock with y up (every dump's, and they are drawn). Another rule, or another side: not known. */
    DkRasterizerState rast;
    memcpy(&rast, &s->rast, sizeof(rast));
    for (uint32_t i = 0; rast.cullMode != DkFace_None && i < 6u; i += 3u) {
        const float *const p0 = ndc[ix[i]], *const p1 = ndc[ix[i + 1u]], *const p2 = ndc[ix[i + 2u]];
        if (rast.cullMode != DkFace_Back || rast.frontFace != DkFrontFace_CCW || !((p1[0] - p0[0]) * (p2[1] - p0[1]) - (p1[1] - p0[1]) * (p2[0] - p0[0]) > 0.0f)) {
            return ml_tile_no(11);
        }
    }
    if (key) {
        uint8_t *k = key;
        memset(key, 0, 240);
#define ML_PUT(x) (memcpy(k, x, sizeof(x)), k += sizeof(x))
        ML_PUT(at);
        ML_PUT(ix);
        ML_PUT(uv);
        ML_PUT(obj);
        ML_PUT(clip);
        ML_PUT(move);
#undef ML_PUT
        memcpy(k, fac, 16);
    }
    return true;
}
_Static_assert(48 + 12 + 16 + 64 + 64 + 16 + 16 <= 240, "a tile's key");

/* The menu's background with the kept ripples; NULL: the game's shader. Called when the draw's own bindings are out. */
static const NvnShader *ml_water(NvnQueueHost *q)
{
    NvnReplayState *const rs = &q->rs;
    static MlSeen s;
    static uint8_t key[sizeof(g_ml.rip.key)];
    ml_now(rs, &s);
    s.draw = g_ml.draw;
    s.op = g_ml.op;
    const NvnTexHost *const h = ml_target(&s.rt);
    if (!h || !g_lk_mode /* copies into its textures are told by gpu_lut_keep */ || !ml_state(q) || !ml_whole(&s, h, ~0u, 0xFu) || s.s[0]->key != ML_COVER_VS) {
        ml_no(MLP_WATER, MLW_STATE);
        return NULL;
    }
    memset(key, 0, sizeof(key));
    if (!ml_tile(rs, &s, 0, 1, key)) {
        ml_no(MLP_WATER, MLW_SHAPE);
        return NULL;
    }
    /* what the shader makes them of: rows 0 to 7 and 9 to 16 of its material (row 8 is the one that moves), and four textures */
    uint32_t at = 240;
    if (!ml_rows(&s, 1, 1, 0, 8, (float *)(void *)(key + at)) || !ml_rows(&s, 1, 1, 9, 8, (float *)(void *)(key + at + 128u))) {
        ml_no(MLP_WATER, MLW_NUMBERS);
        return NULL;
    }
    at += 256u;
    _Static_assert(240u + 256u == ML_RIP_TEX, "the ripples' key");
    for (uint32_t i = 0; i < 4u; i++, at += 12u) {
        const uint32_t hd = ml_handle(&s, 1, i);
        const NvnRegEntry *const e = (hd & 0xFFFFFu) ? nvn_reg_find(false, hd & 0xFFFFFu) : NULL;
        const NvnTexHost *const t = e ? nvn_tex_host(e->slot) : NULL;
        if (!t || !t->ok || t->fini || t->rt_used) {
            ml_no(MLP_WATER, MLW_PICTURE);
            return NULL;
        }
        const uint32_t w[3] = {hd, e->slot, t->gen};
        memcpy(key + at, w, 12);
    }
    const uint32_t size[4] = {h->width, h->height, 0, 0};
    memcpy(key + at, size, 16);
    const uint64_t now = g_presents_seen + 1u;
    if (memcmp(key, g_ml.rip.key, sizeof(key))) { /* a page that turns: its numbers move in every frame, and the picture would be made for nothing */
        memcpy(g_ml.rip.key, key, sizeof(key));
        g_ml.rip.ok = false;
        g_ml.rip.seen = now;
        ml_no(MLP_WATER, MLW_FIRST);
        return NULL;
    }
    const bool stood = g_ml.rip.seen + 1u == now || g_ml.rip.seen == now;
    g_ml.rip.seen = now;
    const NvnShader *const with = fsp_shader(ML_KEY(0xE1A3u, ML_COVER_PS)), *const make = fsp_shader(ML_KEY(0xE1A2u, ML_COVER_PS));
    DkImageView v;
    if (!with || !make || !o2n_menu_ripples(h->width, h->height, &v) || !rs->tex_pool[0] || rs->tex_pool[1] <= ML_DESC) {
        ml_no(MLP_WATER, MLW_SHADER);
        return NULL;
    }
    DkCmdBuf cb = q->cb;
    if (!g_ml.rip.ok || now - g_ml.rip.made > 600u) {
        if (!stood) {
            ml_no(MLP_WATER, MLW_FIRST);
            return NULL;
        }
        const RecDrawIdx *const r = g_ml.draw;
        const DkImageView *const to = &v;
        const DkShader *const sh = &make->shader;
        dkCmdBufBindRenderTargets(cb, &to, 1, NULL);
        dkCmdBufBindShaders(cb, DkStageFlag_Fragment, &sh, 1);
        rs->fsp_bound = 1;
        rs->fsp_cur = make;
        dkCmdBufBindIdxBuffer(cb, (DkIdxFormat)r->type, r->ib);
        dkCmdBufDrawIndexed(cb, (DkPrimitive)r->prim, r->count, r->instances, 0, r->base_vertex, r->base_instance);
        dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
        targets_back(q);
        g_ml.rip.ok = true;
        g_ml.rip.made = now;
        g_o2n_ml_n[MLN_RIPPLES]++;
    }
    /* its descriptor, in the game's pool under an id of the driver's (as mk_view) */
    DkImageDescriptor d;
    dkImageDescriptorInitialize(&d, &v, false, false);
    const uint64_t to = rs->tex_pool[0] + (uint64_t)ML_DESC * sizeof(d);
    static DkImageDescriptor told;
    static uint64_t told_pool;
    const uint8_t *const p = cap_cpu(to, sizeof(d));
    if (!p || told_pool != rs->tex_pool[0] || memcmp(&told, &d, sizeof(d)) || memcmp(p, &d, sizeof(d))) {
        told = d;
        told_pool = rs->tex_pool[0];
        dkCmdBufPushData(cb, to, &d, sizeof(d));
        dkCmdBufBarrier(cb, DkBarrier_Full, DkInvalidateFlags_Descriptors);
    }
    const DkResHandle t = (DkResHandle)ML_DESC;
    dkCmdBufBindTextures(cb, DkStage_Fragment, 0, &t, 1);
    g_bc[0][DkStage_Fragment].tex_m &= ~1u;
    rs->dirty |= NVN_DIRTY_GFX; /* the game's own goes there again with the next draw, whatever that binds */
    g_o2n_ml_n[MLN_WATER]++;
    return with;
}

/* The hero's blur, of which the alpha alone is kept: by the blending (no colour, the alpha as it is) or by the channels. */
static const NvnShader *ml_alpha(NvnQueueHost *q)
{
    const NvnReplayState *const rs = &q->rs;
    DkColorState cs;
    memcpy(&cs, &rs->qc_color, 4);
    const bool on = (cs.blendEnableMask & 1u) != 0;
    if ((rs->have_qc & 7u) != 7u || rs->last_rt.ncolor != 1u || cs.logicOp != DkLogicOp_Copy || (cs.alphaCompareOp && cs.alphaCompareOp != DkCompareOp_Always) || fg_pair(q) || !ml_dumps() ||
        !((rs->qc_chmask & 7u) == 0u || (on && (rs->qc_blend0 & 0x7FFFu) == (0x01088409u & 0x7FFFu)))) {
        return NULL; /* the other blurs, most of them */
    }
    static MlSeen s_;
    ml_now(rs, &s_);
    const uint32_t from = ml_slot(ml_handle(&s_, 1, 1));
    if (!from || nvn_tex_host(from)->levels > 1u) {
        ml_no(MLP_ALPHA, MLW_PICTURE);
        return NULL;
    }
    const NvnShader *const s = fsp_shader(ML_KEY(0xE1A0u, ML_BLUR_PS));
    if (!s) {
        ml_no(MLP_ALPHA, MLW_SHADER);
        return NULL;
    }
    g_o2n_ml_n[MLN_ALPHA]++;
    return s;
}

/* The page's soft edge: blended by its alpha, and its numbers leave the picture as it is where the mask is 0. */
static const NvnShader *ml_edge(NvnQueueHost *q)
{
    const NvnReplayState *const rs = &q->rs;
    static MlSeen s;
    static MlQuad a;
    float c[5][4];
    ml_now(rs, &s);
    s.draw = g_ml.draw;
    s.op = g_ml.op;
    const NvnTexHost *const h = ml_target(&s.rt);
    if (!h || (rs->have_qc & 7u) != 7u || fg_pair(q) || !ml_dumps() || !ml_whole(&s, h, 0x06148C29u, 0xFu)) {
        ml_no(MLP_EDGE, MLW_STATE);
        return NULL;
    }
    if (!ml_quad(&s, 4, h, &a) || !ml_covers(&a, h, true)) {
        ml_no(MLP_EDGE, MLW_SHAPE);
        return NULL;
    }
    if (!ml_rows(&s, 1, 0, 0, 5, &c[0][0]) || c[0][0] != 1.0f || c[0][1] != 1.0f || c[0][2] != 0.0f || !(c[0][3] >= 0.0f && c[0][3] <= 1.0f) || !(c[1][0] >= 0.0f && c[1][0] <= 1.0f) || !(c[2][0] >= 0.0f && c[2][1] >= 0.0f && c[2][2] >= 0.0f) ||
        !(fabsf((c[2][0] + 8.0f * c[2][1] + 8.0f * c[2][2]) * c[3][3] - 1.0f) < 2e-5f)) {
        ml_no(MLP_EDGE, MLW_NUMBERS);
        return NULL;
    }
    const uint32_t from = ml_slot(ml_handle(&s, 1, 2));
    const NvnTexHost *const f = from ? nvn_tex_host(from) : NULL;
    if (!f || from == s.rt.color[0].tex || f->width != h->width || f->height != h->height || (f->format != 0x25u && f->format != 0x9Au)) {
        ml_no(MLP_EDGE, MLW_PICTURE);
        return NULL;
    }
    const NvnShader *const v = fsp_shader(ML_KEY(0xE1A1u, ML_EDGE_PS));
    if (!v) {
        ml_no(MLP_EDGE, MLW_SHADER);
        return NULL;
    }
    g_o2n_ml_n[MLN_EDGE]++;
    return v;
}

/* The copy of the page (OP_DRAW, FTexturePS, not mixed with anything) that the hero goes over next: left out, and what it copies is his draw's third texture. */
static struct {
    uint64_t frame;
    uint32_t handle; /* the page's, 0: nothing is held back */
    const NvnShader *with;
} g_ml_hero;

static __attribute__((noinline)) bool ml_hero(NvnQueueHost *q)
{
    const NvnReplayState *const rs = &q->rs;
    static MlSeen s;
    static MlQuad a;
    float c[2][4];
    ml_now(rs, &s);
    s.draw = g_ml.draw;
    s.op = OP_DRAW;
    const NvnTexHost *const h = ml_target(&s.rt);
    if (!h || window_tex(s.rt.color[0].tex) || !ml_state(q) || !ml_whole(&s, h, 0x01048211u, 0xFu)) {
        return false; /* another copy */
    }
    Ahead at = ml_ahead();
    static MlSeen n;
    n = s;
    if (!ml_next(&at, &n, false) || !n.s[0] || !n.s[1] || n.s[1]->key != ML_HERO_PS || n.s[0]->key != ML_HERO_VS) {
        return false; /* no hero on this page */
    }
    if (n.rt.color[0].tex != s.rt.color[0].tex || !ml_target(&n.rt) || !ml_whole(&n, h, 0x06048C29u, 0xFu) || rs->rast.cullMode != DkFace_None || (n.rast & 0x7Fu) != (s.rast & 0x7Fu)) { /* (what is culled: ml_tile) */
        ml_no(MLP_HERO, MLW_STATE);
        return false;
    }
    if (!ml_quad(&s, 4, h, &a) || !ml_covers(&a, h, true)) {
        ml_no(MLP_HERO, MLW_SHAPE);
        return false;
    }
    if (!ml_rows(&s, 1, 0, 0, 2, &c[0][0]) || c[0][0] != 1.0f || c[0][1] != 1.0f || c[0][2] != 0.0f) {
        ml_no(MLP_HERO, MLW_NUMBERS);
        return false;
    }
    const uint32_t page = ml_handle(&s, 1, 0), from = ml_slot(page), him = ml_slot(ml_handle(&n, 1, 0));
    const NvnTexHost *const f = from ? nvn_tex_host(from) : NULL;
    if (!f || !him || from == s.rt.color[0].tex || him == s.rt.color[0].tex || f->width != h->width || f->height != h->height || (f->format != 0x25u && f->format != 0x9Au)) {
        ml_no(MLP_HERO, MLW_PICTURE);
        return false;
    }
    if (!ml_tile(rs, &n, 1, 2, NULL)) { /* his quad has to cover what the copy did */
        ml_no(MLP_HERO, MLW_SHAPE);
        return false;
    }
    g_ml_hero.with = fsp_shader(ML_KEY(0xE1A5u, ML_HERO_PS));
    if (!g_ml_hero.with || n.s[0]->scratch > q->scratch || n.s[1]->scratch > q->scratch) { /* else his draw would not go out, and the copy is gone */
        ml_no(MLP_HERO, MLW_SHADER);
        return false;
    }
    g_ml_hero.frame = g_presents_seen + 1u;
    g_ml_hero.handle = page;
    return true;
}

/* FFXAAPS of a picture taken: does the copy of the scene's alpha into the same target come next? Then this draw writes it, and that one is left out. */
static struct {
    uint64_t frame;
    uint32_t handle;
    const NvnShader *with;
} g_ml_fxaa;

static __attribute__((noinline)) void ml_outline(NvnQueueHost *q)
{
    const NvnReplayState *const rs = &q->rs;
    static MlSeen s, n;
    float c[3][4];
    ml_now(rs, &s);
    s.draw = g_ml.draw;
    s.op = OP_DRAW_IDX;
    const NvnTexHost *const h = ml_target(&s.rt);
    if (!h || window_tex(s.rt.color[0].tex) || !ml_state(q) || !ml_whole(&s, h, ~0u, 0xFu) || s.s[0]->key != ML_FXAA_VS) {
        ml_no(MLP_OUTLINE, MLW_STATE);
        return;
    }
    Ahead at = ml_ahead();
    n = s;
    if (!ml_next(&at, &n, false) || !n.s[0] || !n.s[1] || n.s[1]->key != ML_COPY_PS || n.s[0]->key != ML_COPY_VS || n.op != OP_DRAW_IDX) {
        ml_no(MLP_OUTLINE, MLW_LIST);
        return;
    }
    const RecDrawIdx *const r = n.draw, *const o = s.draw;
    if (n.rt.color[0].tex != s.rt.color[0].tex || !ml_target(&n.rt) || !ml_whole(&n, h, ~0u, 8u) || (n.rast & 0x1FFFFu) != (s.rast & 0x1FFFFu) || r->count != 3u || o->count != 3u || r->instances != 1u || o->instances != 1u) {
        ml_no(MLP_OUTLINE, MLW_STATE);
        return;
    }
    const uint32_t scene = ml_handle(&n, 1, 0), from = ml_slot(scene);
    const NvnTexHost *const f = from ? nvn_tex_host(from) : NULL;
    if (!f || from == s.rt.color[0].tex || f->width < h->width || f->height < h->height || f->format != 0x29u) {
        ml_no(MLP_OUTLINE, MLW_PICTURE);
        return;
    }
    /* The engine's rectangle (DrawRectangle): place and coordinate are pixels of the target and of the texture, one to one from the corner on. */
    const float w = (float)h->width, t = (float)h->height;
    if (!ml_rows(&n, 0, 0, 0, 3, &c[0][0]) || c[0][0] != w || c[0][1] != t || c[0][2] != 0.0f || c[0][3] != 0.0f || c[1][0] != w || c[1][1] != t || c[1][2] != 0.0f || c[1][3] != 0.0f || fabsf(c[2][0] * w - 1.0f) > 1e-6f ||
        fabsf(c[2][1] * t - 1.0f) > 1e-6f || fabsf(c[2][2] * (float)f->width - 1.0f) > 1e-6f || fabsf(c[2][3] * (float)f->height - 1.0f) > 1e-6f) {
        ml_no(MLP_OUTLINE, MLW_NUMBERS);
        return;
    }
    /* and this draw covers all of it: the same rectangle (its numbers lie in the second buffer) */
    if (!ml_rows(&s, 0, 1, 0, 3, &c[0][0]) || c[0][0] != w || c[0][1] != t || c[0][2] != 0.0f || c[0][3] != 0.0f || fabsf(c[2][0] * w - 1.0f) > 1e-6f || fabsf(c[2][1] * t - 1.0f) > 1e-6f) {
        ml_no(MLP_OUTLINE, MLW_SHAPE);
        return;
    }
    g_ml_fxaa.with = fsp_shader(ML_KEY(0xE1A4u, ML_FXAA_PS));
    if (!g_ml_fxaa.with) {
        ml_no(MLP_OUTLINE, MLW_SHADER);
        return;
    }
    g_ml_fxaa.frame = g_presents_seen + 1u;
    g_ml_fxaa.handle = scene;
}

/* fsp_plan: a shader of this part in place of the draw's; its bindings are out. */
static const NvnShader *ml_pick(NvnQueueHost *q)
{
    NvnReplayState *const rs = &q->rs;
    const uint32_t on = g_ml_live;
    const NvnShader *const f = stage_shader(rs, DkStage_Fragment);
    if (__builtin_expect(!f || !f->ml, 1) || q != &g_nvn.queues[0] || rs->fs_off || rs->fsp_stats || rs->gover[DkStage_Fragment] || rs->unshown) {
        return NULL;
    }
    const uint64_t now = g_presents_seen + 1u;
    const NvnShader *with = NULL;
    uint32_t at = 0, handle = 0;
    switch (f->ml) {
    case ML_IS_BLUR:
        return (on & ML_ALPHA) ? ml_alpha(q) : NULL;
    case ML_IS_EDGE:
        return (on & ML_EDGE) ? ml_edge(q) : NULL;
    case ML_IS_COVER:
        return (on & ML_WATER) ? ml_water(q) : NULL;
    case ML_IS_HERO:
        if (g_ml_hero.handle && g_ml_hero.frame == now) {
            with = g_ml_hero.with;
            at = 2;
            handle = g_ml_hero.handle;
            g_ml_hero.handle = 0;
            g_o2n_ml_n[MLN_HERO]++;
        }
        break;
    case ML_IS_FXAA:
        if (g_ml_fxaa.handle && g_ml_fxaa.frame == now) {
            with = g_ml_fxaa.with;
            at = 1;
            handle = g_ml_fxaa.handle;
            g_ml_fxaa.handle = 0;
            g_ml.skip = 1;
            g_ml.skip_frame = now;
            g_ml.skip_key[7] = ML_COPY_PS;
            g_o2n_ml_n[MLN_OUTLINE]++;
        }
        break;
    default:
        break;
    }
    if (with) {
        const DkResHandle t = (DkResHandle)handle;
        dkCmdBufBindTextures(q->cb, DkStage_Fragment, at, &t, 1);
        g_bc[0][DkStage_Fragment].tex_m &= ~(1u << at);
        rs->dirty |= NVN_DIRTY_GFX;
        if (f->ml == ML_IS_HERO) { /* it mixes by itself: the blending off for this draw (ml_after) */
            DkColorState cs;
            memcpy(&cs, &rs->qc_color, 4);
            cs.blendEnableMask &= ~1u;
            dkCmdBufBindColorState(q->cb, &cs);
            g_ml_unblended = true;
        }
    }
    return with;
}

/* Behind the hero's draw: the game's colour state again. */
static void ml_after(NvnQueueHost *q)
{
    g_ml_unblended = false;
    color_state_bind(q);
}

/* What a draw with one of this part's shaders comes to: true where it is left out. */
static bool ml_leaves(NvnQueueHost *q, uint32_t op, const void *pl, const NvnShader *f)
{
    NvnReplayState *const rs = &q->rs;
    const uint32_t on = g_ml_live;
    if (__builtin_expect(!f || !f->ml, 1)) {
        return false;
    }
    switch (f->ml) {
    case ML_IS_PAPER:
        return (on & ML_PAPER) && ml_paper(q);
    case ML_IS_FILL:
        if ((on & ML_PAPER) && op == OP_DRAW && !(rs->qc_color & 1u) && rs->last_rt.ncolor == 1u && rs->last_rt.color[0].tex == g_ml.paper.w[0] && ((const RecDraw *)pl)->count == 4u) {
            return ml_paper_clear(q);
        }
        return (on & ML_BACK) && op == OP_DRAW && (rs->qc_blend0 & ML_PLAIN) == 0x02048C29u && rs->last_rt.ncolor == 1u && ((const RecDraw *)pl)->count == 4u && !window_tex(rs->last_rt.color[0].tex) && ml_back(q);
    case ML_IS_TEX:
        return (on & ML_HERO) && op == OP_DRAW && (rs->qc_blend0 & ML_PLAIN) == 0x01048211u && rs->last_rt.ncolor == 1u && ((const RecDraw *)pl)->count == 4u && ml_hero(q);
    case ML_IS_FXAA:
        if ((on & ML_SHOT) && op == OP_DRAW_IDX && g_us.shot) {
            ml_outline(q);
        }
        return false;
    case ML_IS_HALF:
        return (on & ML_SHOT) && op == OP_DRAW_IDX && g_us.shot && ml_half(q);
    default:
        return false;
    }
}

/* A draw on the first queue, before anything is done for it: true where it is left out (or done here). next: the record behind it. */
static bool ml_draw(NvnQueueHost *q, uint32_t op, const void *pl, const uint8_t *next)
{
    NvnReplayState *const rs = &q->rs;
    const uint32_t on = g_ml_live;
    const NvnShader *const f = stage_shader(rs, DkStage_Fragment);
    if (__builtin_expect(g_ml_unblended, 0)) { /* the hero's draw did not come to its end */
        ml_after(q);
    }
    if (__builtin_expect(g_ml.skip != 0u, 0)) {
        if (g_ml.skip_frame == g_presents_seen + 1u && f && f->key == g_ml.skip_key[8u - g_ml.skip]) {
            g_ml.skip--;
            lk_wrote_over(rs->lk_rt_over); /* its target is written all the same, by the pass that did its work */
            return true;
        }
        g_ml.skip = 0; /* cannot be: the list was read ahead of */
        g_o2n_ml_n[MLN_BROKE]++;
    }
    g_ml.next = next;
    g_ml.draw = pl;
    g_ml.op = op;
    g_ml.paper_out = false;
    g_ml_keep = 0;
    g_ml_fxaa.handle = 0; /* one that a draw left behind which never came to ml_pick is not the next one's */
    if (__builtin_expect(g_ml_hero.handle != 0u, 0) && (g_ml_hero.frame != g_presents_seen + 1u || !f || f->ml != ML_IS_HERO)) {
        g_ml_hero.handle = 0; /* cannot be: he comes next. The copy under him is gone */
        g_o2n_ml_n[MLN_BROKE]++;
    }
    if (g_ml.black && rs->last_rt.ncolor && rs->last_rt.color[0].tex == g_ml.black) {
        g_ml.black = 0; /* drawn into: not black for the histogram any more */
    }
    if ((on & ML_GBUF) && g_us.shot && rs->last_rt.ncolor >= 4u && ml_dumps()) {
        ml_scene(rs);
    }
    const bool left = ml_leaves(q, op, pl, f);
    if (!left && __builtin_expect(rs->lk_rt_over >> ML_AT_HIS != 0u, 0)) {
        const uint8_t tables = (uint8_t)((1u << LK_TABLES) - 1u);
        lk_wrote_over(rs->lk_rt_over & ~tables); /* a draw into what stands still; some never come to draw_ready (quads that are clears) */
        rs->lk_rt_over &= tables;                /* that is told: gpu_menu_blur's passes and the others that ask need not stand back for it */
    }
    if (__builtin_expect(g_ml.paper_out, 0)) { /* the paper is made by this draw: watched from here on, and the draw itself is no harm to it */
        const NvnTexHost *const h = nvn_tex_host(g_ml.paper.w[0]), *const p = nvn_tex_host(g_ml.paper.w[2]);
        g_ml.paper_out = false;
        if (h && p && ml_watch(ML_AT_PAPER, h) && ml_watch(ML_AT_PHOTO, p)) {
            rs->lk_rt_over = lk_rt_over(&rs->last_rt);
            g_ml_keep = 1u << ML_AT_PAPER;
        }
    }
    return left;
}

/* The switch goes from 0 to something: what was kept before was not told of what has been written since. */
static void ml_wake(void)
{
    g_ml.rip.ok = false;
    for (uint32_t i = LK_TABLES; i < LK_PLACES; i++) {
        g_lk_t[i].valid = 0;
    }
}

static void ml_gone(void)
{
    o2n_menu_device_gone();
    memset(&g_ml, 0, sizeof(g_ml));
    memset(&g_ml_hero, 0, sizeof(g_ml_hero));
    memset(&g_ml_fxaa, 0, sizeof(g_ml_fxaa));
    memset(&g_lk_t[LK_TABLES], 0, (LK_PLACES - LK_TABLES) * sizeof(g_lk_t[0]));
    g_ml_unblended = false;
    g_ml_keep = 0;
}

/* gpu_lut_keep left a grading table's draw out: one of the pictures beside the main view? */
static void ml_table(uint32_t format)
{
    g_o2n_ml_n[MLN_LUT] += format == 0x29u || g_us.shot;
}

/* The frame pacing window's line, when there was anything. */
static void ml_window_log(uint64_t n)
{
    static uint32_t was[MLN_COUNT], no_was;
    uint32_t d[MLN_COUNT], any = 0, no = 0;
    for (uint32_t i = 0; i < MLN_COUNT; i++) {
        d[i] = g_o2n_ml_n[i] - was[i];
        was[i] = g_o2n_ml_n[i];
        any |= d[i];
    }
    for (uint32_t i = 0; i < MLP_COUNT; i++) {
        for (uint32_t k = 0; k < MLW_COUNT; k++) {
            no += g_o2n_ml_no[i][k];
        }
    }
    if (any || no != no_was) {
        O2N_INFO("frame pacing: gpu_menu_lean, in %lu frames: views hidden behind signs %u, waters in one pass %u, blurs with one read %u, edges %u, backgrounds with kept ripples %u (%u made), heroes with their copy %u, outlines with the alpha %u, "
                 "half pictures left out %u, scenes with their surfaces shut %u, tables kept %u, black half pictures %u, histograms of black %u, papers kept %u; refused %u; broken off %u",
                 (unsigned long)n, d[MLN_VEIL], d[MLN_BACK], d[MLN_ALPHA], d[MLN_EDGE], d[MLN_WATER], d[MLN_RIPPLES], d[MLN_HERO], d[MLN_OUTLINE], d[MLN_HALF], d[MLN_GBUF], d[MLN_LUT], d[MLN_BLACK], d[MLN_HISTOGRAM], d[MLN_PAPER], no - no_was, d[MLN_BROKE]);
    }
    no_was = no;
}
