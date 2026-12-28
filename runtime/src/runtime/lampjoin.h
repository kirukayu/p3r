/* lampjoin.h (P3R fork): gpu_lamp_join (o2n/config.h, notes/lean/lights). A part of nvn_dk.c, included behind the looks ahead it is made of (ahead_next, vn_*); service thread.
 *
 * A lamp that throws a shadow comes as five passes: its shadow mask is cleared to 1 (the engine's quad: fill_draw), a volume counts in the stencil which pixels lie in the light (spots alone), the projection reads the
 * shadow map there and puts the shadow into the mask, a light function may darken the mask further (the lesser of the two stays), and the lamp's light reads the mask back. Nobody else reads it. The joined modules read the
 * shadow map, and the light function's picture, in the light's own draw, cut to the mask's 8 bits as the hardware cuts, so the light is the same to the bit; the other passes go away.
 *
 * lj_look: at the mask's clear the records ahead are walked up to the light that reads it, over records known to be harmless alone and inside this submit alone. Everything the light will have bound is known there, and
 * everything is tested before the first pass is left out: what does not fit in any way goes out as ever. What was found is a list of record numbers (NvnQueueHost.records): the replay meets the very records that were
 * looked at. States, bindings and barriers in between are replayed as always, so the light finds the map as the projection would have.
 *
 * lj_people: in the lounge the directional light lights people alone (light channel 2), and its projections shade the whole screen for 1.5 % of the pixels. When the light that reads the mask next is for people alone, the
 * projections go out through a form that asks the channel picture first. It needs two things of the light's, found by the same look ahead: its uniform buffer 1 and the channel picture. */

enum {
    LJN_SPOT,   /* 0 lamps joined: spots, */
    LJN_FUNC,   /* 1 spots with a light function, */
    LJN_CUBE,   /* 2 cubes */
    LJN_PEOPLE, /* 3 the sun's projections drawn through the form for people */
    LJN_ASKED,  /* 4 looks ahead from a mask's clear: as many as 0 to 2 and 5 to 14 together */
    LJN_DUMP,   /* 5 refused: a frame dump is being taken: it shows the game's own order */
    LJN_OFF,    /* 6 this kind is switched off */
    LJN_PLAIN,  /* 7 another shading model is in the G-buffer or none was seen 1, the light reads another B than the one watched 2 */
    LJN_END,    /* 8 no light in what is left of the submit 1, a broken list 2, too far 3 */
    LJN_REC,    /* 9 a record in between that is not known to be harmless (which: its number, nvn_priv.h OP_*) */
    LJN_DRAW,   /* 10 draws others than the ones known: a program never used yet 1, in between not into the light volumes 2, in between reads the mask 3, a pass with other targets 4, a pass of another kind 5, two of a
                   kind or another order 6, a light without a projection 7, a cube with a light function 8, the light's own targets or stages 9 */
    LJN_STATE,  /* 11 states of a pass: stages 1, stencil values 2, channel mask 3, depth and stencil 4, colour state 5, blend 6, multisampling 7; another viewport than the light's 8, another size 9, not the area the
                   clear covers 10, could leave out a part of what its mesh covers: depth bounds, a depth range other than 0 to 1, lines, another side culled than the engine culls 11 */
    LJN_BIND,   /* 12 something bound is not what the light has: mask 1, the light's buffers 2, View 3, a pass's own buffer 4, depth 5, normals 6, shadow map or picture 7, a handle that cannot be read 8 */
    LJN_WORDS,  /* 13 numbers: no row of shaders.mats 1, no shadow bits 2, the projection's 3, the light function's 4, its reach 5 */
    LJN_LOAD,   /* 14 its module: another one came from the pack in this frame 1, not in the pack 2 */
    LJN_BROKE,  /* 15 the light was not the one foreseen, its passes already left out: has to be 0; it switches itself off */
    LJN_READ,   /* 16 (LJB_WATCH) a draw or a dispatch read a mask whose passes were left out, or one with the people's shadow alone in it that was not the light it was made for: has to be 0 */
    LJN_PASKED, /* 17 looks ahead from a projection of the sun's: one in each frame, but where the sun is the world's in every eighth */
    LJN_PNO,    /* 18 noes: no light in sight 1, a record, or a program never used yet 2, another draw stands before it than a light volume's (the plain sun reads the mask) 3, the light's bindings 4, View or viewport 5, sizes 6, cannot be read 7, it lights the world 8, a wide source 9,
                   the light's row 10; and for each projection behind a yes: its own row 11, the module 12 */
    LJN_LEFT,   /* 19 draws left out: clears, volumes, projections, light functions */
    LJN_RECS,   /* 20 records looked at */
    LJN_TICKS,  /* 21 what the looks took, ticks of 19.2 MHz */
    LJN_COUNT = 24
};
volatile uint32_t g_o2n_lj_n[LJN_COUNT];
volatile uint32_t g_o2n_lj_why[LJN_COUNT]; /* beside a refusal: which one it was the last time */
volatile uint32_t g_o2n_lj_key[2];         /* the pixel shader at which a look from a mask's clear was given up last (or LJN_READ's), high word first; 0: none was bound there */

#define LJ_VIEW_BYTES 0x1690u /* the engine's View buffer */
#define LJ_FAR 640u           /* records from a clear to its light: 170 to 255 in 44 lamps of 25 frame dumps */

/* What the pixel stage, its states and the targets will hold at a record ahead. */
typedef struct {
    const NvnShader *fs; /* NULL: none is bound, or odd: its program is not loaded */
    const RecRenderTargets *rt;
    const uint8_t *srv;  /* the stage's table of handles, NULL: not known */
    uint64_t table[2];   /* and what it is bound as */
    uint64_t ubo[2][2];
    uint32_t srv_n, ds[2], color, chmask, blend, rast;
    uint8_t sten[3][2];  /* write masks, references, value masks: front, back */
    float vp[4], range[2];
    uint32_t sc[4];
    bool odd, stages, ms, bounds; /* stages: a geometry or tessellation shader; ms: more than one sample, or tricks with them; bounds: the depth bounds test */
} LjSee;

/* One of the passes as it stands in the list. */
typedef struct {
    uint32_t n; /* its record, counted from the clear's; 0: there is none */
    uint32_t kind;
    uint64_t own[2], view[2];
    uint32_t z, normals, map; /* handles: depth, normals (0: it reads none), the shadow map or the light function's picture */
    float vp[4];
    int32_t at[4]; /* viewport cut with the scissor */
} LjPass;

static struct {
    uint64_t rec[4]; /* the records to come: up to three passes, then the light */
    uint32_t n, i;
    bool keep; /* LJB_KEEP */
    const NvnShader *light, *sh;
    uint64_t view, lamp; /* its uniform buffers 0 and 1, to know it again */
    DkBufExtents ubo[2]; /* for 4 and 5: the projection's own, the light function's own */
    DkResHandle tex[2];  /* for 10 and 11: the shadow map, the light function's picture */
} g_lj;
static struct { /* what the last look ahead from a projection of the sun's found: it holds up to the light it found */
    uint64_t from, view[2];
    uint64_t yes_at, rest, counted; /* the present + 1 of the last yes; the one from which on it is worth asking again; the record of the last projection counted (draw_ready may come twice) */
    DkViewport vp;
    uint32_t span, mask;
    bool yes, waited; /* waited: the barrier in front of the first of them is out */
    DkBufExtents light;
    DkResHandle channels;
} g_ljp;
static struct {
    const NvnShader *sh;
    bool tried;
} g_lj_mod[7]; /* spot, spot with a light function, cube: for 4ebcf1b0..., then for 2b4a127d...; the projection for people */
static uint64_t g_lj_loaded; /* the present + 1 in which the last of them came from the pack */

/* The device is gone, and every shader with it. */
static void lj_gone(void)
{
    memset(&g_lj, 0, sizeof(g_lj));
    memset(&g_ljp, 0, sizeof(g_ljp));
    memset(g_lj_mod, 0, sizeof(g_lj_mod));
    g_lj_loaded = 0;
    g_lj_rec = g_lj_now = ~0ull;
    g_lj_stale = g_lj_half = 0;
}

/* One a frame comes from the pack; the lights go out the old way until theirs is there. *id: why there is none. */
static const NvnShader *lj_module(uint32_t i, uint64_t of, uint32_t *id)
{
    static const uint16_t k_top[4] = {0xFAB1u, 0xFAC1u, 0xFAD1u, 0xFAE2u};
    if (!g_lj_mod[i].tried) {
        const uint64_t now = g_presents_seen + 1u;
        if (g_lj_loaded == now) {
            *id = 1;
            return NULL;
        }
        g_lj_loaded = now;
        g_lj_mod[i].tried = true;
        const uint64_t key = (uint64_t)k_top[i == 6u ? 3u : i % 3u] << 48 | (of & 0xFFFFFFFFFFFFull);
        const NvnShader *v = load_shader(key);
        if (!v || v->dk_stage != DkStage_Fragment || v->scratch > g_queue_scratch) {
            O2N_ERR("NVN: gpu_lamp_join: module %016lx is not in the pack, or no pixel shader: its lights stay as they are", (unsigned long)key);
            v = NULL;
        }
        g_lj_mod[i].sh = v;
    }
    *id = 2;
    return g_lj_mod[i].sh;
}

/* The handle the shader will make for its texture `binding` out of the table bound then (as c2tex_handle makes it). */
static bool lj_handle(const NvnShader *s, uint32_t binding, const LjSee *a, uint32_t *h)
{
    for (uint32_t k = 0; k < s->nc2tex; k++) {
        const NvnC2Tex *t = &s->c2tex[k];
        if (t->binding != binding || (t->kind & O2N_PACK_C2_AS_IMAGE)) {
            continue;
        }
        const uint32_t kind = t->kind & O2N_PACK_C2_KIND;
        uint32_t w = 0;
        if (!(t->kind & O2N_PACK_C2_SRV) || !a->srv || (t->tex & 3u) || t->tex + 4u > a->srv_n) {
            return false;
        }
        memcpy(h, a->srv + t->tex, 4);
        if (kind == O2N_PACK_C2_SAMP_IMM) {
            w = (uint32_t)t->samp << 20;
        } else if (kind != O2N_PACK_C2_ALONE) {
            if ((t->samp & 3u) || t->samp + 4u > a->srv_n) {
                return false;
            }
            memcpy(&w, a->srv + t->samp, 4);
            w = kind == O2N_PACK_C2_SAMP_ID ? w << 20 : w;
        }
        *h |= w;
        return (*h & 0xFFFFFu) != 0u;
    }
    return false;
}

static uint32_t lj_slot(uint32_t handle)
{
    const NvnRegEntry *e = (handle & 0xFFFFFu) ? nvn_reg_find(false, handle & 0xFFFFFu) : NULL;
    return e ? e->slot : 0u;
}

/* A row of a uniform buffer the CPU wrote; false: not to be read now. */
static bool lj_vec(const uint64_t u[2], uint32_t vec4, void *v)
{
    const uint64_t at = u[0] + (uint64_t)vec4 * 16u;
    const uint8_t *p = u[0] && ((uint64_t)vec4 + 1u) * 16u <= u[1] && !fold_gpu_pending(at, at + 16u) ? fold_cpu(at, 16) : NULL;
    if (p) {
        memcpy(v, p, 16);
    }
    return p != NULL;
}

/* The top of the variant's key in the row of shaders.mats that will hold for this draw, 0: none (fsm_pick, for a draw ahead; the G-buffer has been found plain). */
static uint32_t lj_row(const NvnShader *f, const LjSee *a)
{
    const FsMat *m = f->mat;
    if (!m || (m->slots & ~3u)) {
        return 0;
    }
    FsMatDraw d;
    d.v_ok = d.x_ok = d.x_byte = 0;
    d.al16 = true;
    d.have = FSMAT_NEED_PLAIN;
    for (uint32_t i = 0; i < m->nvec; i++) {
        const FsMatVec *v = &g_fsm.vec[m->vec + i];
        d.v_ok |= (uint32_t)lj_vec(a->ubo[v->slot], v->vec4, d.v[i]) << i;
    }
    for (uint32_t i = 0; i < m->ntex; i++) {
        uint32_t h;
        bool byte = false;
        if (lj_handle(f, g_fsm.tex[m->tex + i], a, &h) && fsm_texel(h, &d.x[i], &byte)) {
            d.x_ok |= 1u << i;
            d.x_byte |= (uint32_t)byte << i;
        }
    }
    const int32_t r = fsmat_pick(&g_fsm, m, &d);
    return r < 0 ? 0u : (uint32_t)(g_fsm.row[r].key >> 48);
}

/* As it stands at the draw that is replayed now. */
static void lj_here(const NvnReplayState *rs, LjSee *a)
{
    a->fs = stage_shader(rs, DkStage_Fragment);
    a->odd = false;
    a->stages = rs->gprog[DkStage_Geometry] || rs->gprog[DkStage_TessCtrl] || rs->gprog[DkStage_TessEval];
    a->ms = rs->ms_odd != 0;
    a->rt = &rs->last_rt;
    a->srv = rs->srv_snap_ok[NVN_STAGE_FRAGMENT] ? rs->srv_snap[NVN_STAGE_FRAGMENT] : NULL;
    memcpy(a->table, rs->ubo[NVN_STAGE_FRAGMENT][O2N_PACK_SRV_UBO], sizeof(a->table));
    a->srv_n = rs->srv_snap_n[NVN_STAGE_FRAGMENT] < a->table[1] ? rs->srv_snap_n[NVN_STAGE_FRAGMENT] : (uint32_t)a->table[1];
    memcpy(a->ubo, rs->ubo[NVN_STAGE_FRAGMENT], sizeof(a->ubo));
    memcpy(a->ds, &rs->ds, sizeof(a->ds));
    a->color = rs->qc_color;
    a->chmask = rs->qc_chmask;
    a->blend = rs->qc_blend0;
    memcpy(a->sten[0], rs->stencil_mask, 2);
    memcpy(a->sten[1], rs->stencil_ref, 2);
    memcpy(a->sten[2], rs->stencil_vmask, 2);
    a->vp[0] = rs->vp[0].x;
    a->vp[1] = rs->vp[0].y;
    a->vp[2] = rs->vp[0].width;
    a->vp[3] = rs->vp[0].height;
    a->range[0] = rs->vp[0].near;
    a->range[1] = rs->vp[0].far;
    a->bounds = rs->depth_bounds;
    memcpy(&a->rast, &rs->rast, sizeof(a->rast));
    const DkScissor s = rs->have_sc0 ? rs->sc0 : (DkScissor){0, 0, 0xFFFFu, 0xFFFFu};
    a->sc[0] = s.x;
    a->sc[1] = s.y;
    a->sc[2] = s.width;
    a->sc[3] = s.height;
}

/* A record ahead: 0 a state, a binding or an order, taken in if it concerns us; 1 a draw; 2 anything else: nobody has looked at what it could do between a pass and the light. */
static uint32_t lj_step(LjSee *a, uint32_t op, const void *pl, uint32_t size)
{
    const RecWords *w = pl;
    switch (op) {
    case OP_PROGRAM: {
        const RecProgram *p = pl;
        const NvnProgHost *h = p->prog ? nvn_prog_host(p->prog) : NULL;
        const uint32_t more = 1u << NVN_STAGE_GEOMETRY | 1u << NVN_STAGE_TESS_CONTROL | 1u << NVN_STAGE_TESS_EVALUATION;
        if (p->stages & 1u << NVN_STAGE_FRAGMENT) {
            a->fs = NULL;
            a->odd = p->prog && (!h || h->state != 1u);
            for (uint32_t i = 0; h && h->state == 1u && i < h->n; i++) {
                a->fs = h->sh[i] && h->sh[i]->dk_stage == DkStage_Fragment ? h->sh[i] : a->fs;
            }
        }
        if (p->prog && (p->stages & more)) {
            a->stages = true;
        } else if (!p->prog && (p->stages & 1u << NVN_STAGE_GEOMETRY)) {
            a->stages = false; /* the engine unbinds the three one after the other, and has no tessellation here */
        }
        return 0;
    }
    case OP_UBO: {
        const RecBuffer *r = pl;
        if (r->stage == NVN_STAGE_FRAGMENT && r->slot < 2u) {
            a->ubo[r->slot][0] = r->addr;
            a->ubo[r->slot][1] = r->size;
        } else if (r->stage == NVN_STAGE_FRAGMENT && r->slot == O2N_PACK_SRV_UBO) {
            a->table[0] = r->addr;
            a->table[1] = r->size;
            a->srv = NULL; /* its bytes come next */
        }
        return 0;
    }
    case OP_SRV_SNAP: {
        const RecSrvSnap *r = pl;
        if (r->stage == NVN_STAGE_FRAGMENT && r->size <= NVN_SRV_SNAP_MAX && r->size <= size - sizeof(*r) && r->addr == a->table[0]) { /* as the replay takes it, and srv_bytes reads it */
            a->srv = r->data;
            a->srv_n = r->size < a->table[1] ? r->size : (uint32_t)a->table[1];
        }
        return 0;
    }
    case OP_RENDER_TARGETS:
        a->rt = pl;
        return 0;
    case OP_BLEND:
        a->blend = (w->words[0] & 7u) ? a->blend : w->words[1];
        return 0;
    case OP_COLOR:
        a->color = w->words[0];
        return 0;
    case OP_CHMASK:
        a->chmask = w->words[0];
        return 0;
    case OP_DEPTH_STENCIL:
        memcpy(a->ds, w->words, sizeof(a->ds));
        return 0;
    case OP_STENCIL:
        for (uint32_t i = 0; i < 2u && w->words[0] < 3u; i++) {
            if (w->words[1] >> i & 1u) {
                a->sten[w->words[0]][i] = (uint8_t)w->words[2];
            }
        }
        return 0;
    case OP_VIEWPORTS: {
        const RecFloats *r = pl;
        if (!r->first && r->n) {
            memcpy(a->vp, r->v, sizeof(a->vp));
        }
        return 0;
    }
    case OP_SCISSORS: {
        const RecInts *r = pl;
        for (uint32_t i = 0; !r->first && r->n && i < 4u; i++) {
            a->sc[i] = r->v[i] < 0 ? 0u : (uint32_t)r->v[i];
        }
        return 0;
    }
    case OP_MULTISAMPLE: { /* as the replay finds ms_odd */
        NvnMultisampleState m;
        memcpy(&m, w->words, sizeof(m));
        a->ms = m.samples > 1u || (m.enable && m.raster_samples > 1u) || m.alpha_to_coverage || (m.coverage_to_color & NVN_MS_COV2COLOR_ON);
        return 0;
    }
    case OP_COUNTER: /* a time stamp; anything else counted could count the draws that would be left out */
        return ((const RecBuffer *)pl)->stage == 0u || ((const RecBuffer *)pl)->stage == 16u ? 0u : 2u;
    case OP_DEPTH_RANGES: {
        const RecFloats *r = pl;
        if (!r->first && r->n) {
            memcpy(a->range, r->v, sizeof(a->range));
        }
        return 0;
    }
    case OP_POLYGON:
        a->rast = w->words[0];
        return 0;
    case OP_DEPTH_BOUNDS:
        a->bounds = w->words[0] != 0u;
        return 0;
    case OP_SSBO:
    case OP_TEXTURE:
    case OP_IMAGE:
    case OP_SEP_TEXTURE:
    case OP_SEP_SAMPLER:
    case OP_VBUF:
    case OP_VATTRIB:
    case OP_VSTREAM:
    case OP_POLY_OFFSET:
    case OP_PRIM_RESTART:
    case OP_BARRIER:
        return 0;
    case OP_DRAW:
    case OP_DRAW_IDX:
        return 1;
    default:
        return 2;
    }
}

static bool lj_into(const RecRenderTargets *t, uint32_t tex)
{
    for (uint32_t i = 0; i < t->ncolor && i < 8u; i++) {
        if (t->color[i].tex == tex) {
            return true;
        }
    }
    return false;
}

/* Is it a draw into the light volumes, which stands between a lamp's passes or the sun's and stays? */
static bool lj_volumes(const RecRenderTargets *t)
{
    return !t->depth.tex && t->ncolor && t->ncolor <= 2u && vn_vol(t->color[0].tex) && (t->ncolor == 1u || vn_vol(t->color[1].tex));
}

/* Could the draw's pixel shader read this texture? Every doubt is a yes. */
static bool lj_reads(const LjSee *a, uint32_t tex)
{
    if (a->odd) {
        return true;
    }
    if (!a->fs || vn_chain(a->fs->key)) { /* the light for see-through things: shadow maps, a light function, a lamp's profile */
        return false;
    }
    if (a->fs->ntex || a->fs->nimg) {
        return true;
    }
    for (uint32_t k = 0; k < a->fs->nc2tex; k++) {
        const NvnC2Tex *t = &a->fs->c2tex[k];
        uint32_t h = 0;
        if ((t->kind & O2N_PACK_C2_AS_IMAGE) || !c2tex_of(t, a->srv, a->srv_n, &h)) { /* (sf373) both words */
            return true;
        }
        if (lj_slot(h) == tex) {
            return true;
        }
    }
    return false;
}

/* The states of a pass into the mask: 0 as the engine always has them, else what is not (LJN_STATE). They are what makes it one that can be left out: a volume that writes the stencil alone, a projection that sets what the
   volume counted back to 0 and leaves the lesser value in the mask's blue and alpha, a light function that does the same without the stencil; none of them writes the depth. */
static uint32_t lj_state(const LjSee *a, uint32_t kind)
{
    const uint32_t ds = a->ds[0] & 0xF7u; /* bits 3 and 8 to 31 are nobody's: they hold what lay in the game's memory */
    if (a->stages) {
        return 1;
    }
    for (uint32_t i = 0; i < 2u && (kind == LJ_NONE || kind == LJ_SPOT); i++) {
        if (a->sten[0][i] != 0xFFu || a->sten[1][i] || a->sten[2][i] != 0xFFu) {
            return 2;
        }
    }
    if ((a->chmask & 0xFu) != (kind == LJ_NONE ? 0u : 0xCu)) {
        return 3;
    }
    if (kind == LJ_NONE    ? ds != 0x75u || (a->ds[1] != 0x88118711u && a->ds[1] != 0x81818171u) /* nearer or equal, not written; up in front and down behind, where the depth test passes or where it fails */
        : kind == LJ_SPOT ? ds != 0x84u || a->ds[1] != 0x62226222u                              /* no depth test; where the stencil is not 0, and 0 from then on */
                          : ds != 0x71u && ds != 0x80u) {                                       /* no stencil, depth not written: from outside nearer or equal, from inside no test */
        return 4;
    }
    if (kind != LJ_NONE && (a->color & 0xFFF01u) != 0x80301u) { /* blended, no logic operation, no alpha test */
        return 5;
    }
    if (kind != LJ_NONE && (a->blend & 0x3FFFFFFFu) != 0x020A0414u) { /* the lesser of the two, colour and alpha */
        return 6;
    }
    if (a->ms) {
        return 7;
    }
    /* What a pass does not reach keeps the clear's 1, and the joined light would shade it. DkRasterizerState: both sides filled; the volume counts with both, from inside a ball its far side alone is drawn, else the near one. */
    const uint32_t rast = kind == LJ_NONE ? 0x250u : ds == 0x80u ? 0x2D0u : 0x350u;
    return a->bounds || a->range[0] != 0.0f || a->range[1] != 1.0f || (a->rast & 0x3FCu) != rast ? 11u : 0u;
}

/* Viewport cut with scissor, in whole pixels. */
static void lj_region(const LjSee *a, int32_t r[4])
{
    const float x1 = a->vp[0] + a->vp[2], y1 = a->vp[1] + a->vp[3], sx = (float)a->sc[0] + (float)a->sc[2], sy = (float)a->sc[1] + (float)a->sc[3];
    r[0] = (int32_t)fmaxf(a->vp[0], (float)a->sc[0]);
    r[1] = (int32_t)fmaxf(a->vp[1], (float)a->sc[1]);
    r[2] = (int32_t)ceilf(fminf(x1, sx));
    r[3] = (int32_t)ceilf(fminf(y1, sy));
}

static bool lj_size(uint32_t slot, uint32_t s[2])
{
    const NvnTexHost *t = slot ? nvn_tex_host(slot) : NULL;
    s[0] = t ? t->width : 0u;
    s[1] = t ? t->height : 0u;
    return t && t->ok && !t->buffer && t->samples <= 1u;
}

/* What a pass has bound; false: it cannot be read. */
static bool lj_take(const LjSee *a, uint32_t kind, uint32_t n, LjPass *p)
{
    p->n = n;
    p->kind = kind;
    memcpy(p->own, a->ubo[0], sizeof(p->own));
    memcpy(p->view, a->ubo[1], sizeof(p->view));
    memcpy(p->vp, a->vp, sizeof(p->vp));
    lj_region(a, p->at);
    p->normals = 0;
    if (kind == LJ_NONE) {
        return true;
    }
    return lj_handle(a->fs, 0, a, &p->z) && (kind == LJ_FUNC || lj_handle(a->fs, 1, a, &p->normals)) && lj_handle(a->fs, kind == LJ_SPOT ? 4u : kind == LJ_CUBE ? 2u : 1u, a, &p->map);
}

static DkBufExtents lj_extents(const uint64_t u[2])
{
    return (DkBufExtents){u[0], (uint32_t)(u[1] > 0x10000u ? 0x10000u : u[1])}; /* as emit_bindings */
}

#define LJ_NO(what, which)      \
    do {                        \
        *id = (which);          \
        return (uint32_t)(what); \
    } while (0)
/* From the clear of a lamp's mask, the draw that is replayed now, to the light: 0 good, and g_lj is made up; else what speaks against it (LJN_DUMP to LJN_LOAD), *id which of them. *far_: records looked at; *key: the pixel
   shader of the last draw looked at. */
static uint32_t lj_look(NvnQueueHost *q, uint32_t on, uint32_t *id, uint32_t *far_, uint64_t *key)
{
    const NvnReplayState *rs = &q->rs;
    const uint32_t mask = rs->last_rt.color[0].tex;
    if (ddv_running()) {
        LJ_NO(LJN_DUMP, 0);
    }
    if (!g_gbm.tex || !g_gbm.ok || g_gbm.tex == mask) {
        LJ_NO(LJN_PLAIN, 1);
    }
    LjSee a;
    lj_here(rs, &a);
    int32_t clear[4];
    lj_region(&a, clear);
    LjPass v, p, f; /* the volume, the projection, the light function */
    v.n = p.n = f.n = 0;
    uint32_t kind;
    Ahead at = {.c = g_lj_next, .end = g_walk_end, .e = g_walk_next, .list = g_walk_next ? g_sub_i : g_sub_n}; /* of a copied stretch no more than it holds */
    for (;;) {
        const uint32_t *r = *far_ < LJ_FAR ? ahead_next(&at) : NULL;
        if (!r) {
            LJ_NO(LJN_END, at.bad ? 2u : *far_ < LJ_FAR ? 1u : 3u);
        }
        ++*far_;
        const uint32_t s = lj_step(&a, r[0], r + 2, r[1] - 8u);
        if (!s) {
            continue;
        }
        *key = a.fs ? a.fs->key : 0u;
        if (s == 2u) {
            LJ_NO(LJN_REC, r[0]);
        }
        if (a.odd) {
            LJ_NO(LJN_DRAW, 1);
        }
        kind = a.fs ? a.fs->lj : (uint32_t)LJ_NONE;
        if (!lj_into(a.rt, mask)) {
            if (kind == LJ_LAMP || kind == LJ_LAMPC) {
                break;
            }
            if (!lj_volumes(a.rt)) {
                LJ_NO(LJN_DRAW, 2);
            }
            if (lj_reads(&a, mask)) {
                LJ_NO(LJN_DRAW, 3);
            }
            continue;
        }
        if (a.rt->ncolor != 1u || !a.rt->depth.tex) {
            LJ_NO(LJN_DRAW, 4);
        }
        if ((kind != LJ_NONE || a.fs) && kind != LJ_SPOT && kind != LJ_CUBE && kind != LJ_FUNC) {
            LJ_NO(LJN_DRAW, 5); /* the next clear, or a pass nobody knows */
        }
        LjPass *const to = kind == LJ_FUNC ? &f : kind == LJ_NONE ? &v : &p;
        if (to->n || (kind == LJ_NONE && p.n) || (kind == LJ_FUNC && !p.n) || (kind == LJ_SPOT && !v.n) || (kind == LJ_CUBE && v.n)) {
            LJ_NO(LJN_DRAW, 6);
        }
        const uint32_t w = lj_state(&a, kind);
        if (w) {
            LJ_NO(LJN_STATE, w);
        }
        if (!lj_take(&a, kind, *far_, to)) {
            LJ_NO(LJN_BIND, 8);
        }
    }
    /* The light: what it reads against what the passes had. */
    const uint32_t o = kind == LJ_LAMPC; /* its textures stand one further on, the channel picture is the first */
    if (!p.n) {
        LJ_NO(LJN_DRAW, 7);
    }
    if (p.kind == LJ_CUBE && f.n) {
        LJ_NO(LJN_DRAW, 8);
    }
    if (!(on & (p.kind == LJ_CUBE ? LJB_CUBE : LJB_SPOT)) || (f.n && !(on & LJB_FUNC))) {
        LJ_NO(LJN_OFF, p.kind);
    }
    if (a.stages || a.rt->ncolor != 1u || !a.rt->depth.tex || a.rt->color[0].tex == g_gbm.tex || a.fs->scratch > q->scratch) {
        LJ_NO(LJN_DRAW, 9);
    }
    uint32_t hm, hb, hn, hz;
    if (!lj_handle(a.fs, 8u + o, &a, &hm) || !lj_handle(a.fs, 1u + o, &a, &hb) || !lj_handle(a.fs, 2u + o, &a, &hn) || !lj_handle(a.fs, 3u + o, &a, &hz)) {
        LJ_NO(LJN_BIND, 8);
    }
    if (lj_slot(hm) != mask) {
        LJ_NO(LJN_BIND, 1);
    }
    if (lj_slot(hb) != g_gbm.tex) {
        LJ_NO(LJN_PLAIN, 2);
    }
    if (!a.ubo[0][0] || a.ubo[0][1] < LJ_VIEW_BYTES || !a.ubo[1][0] || a.ubo[1][1] < 8u * 16u) {
        LJ_NO(LJN_BIND, 2);
    }
    if (memcmp(p.view, a.ubo[0], sizeof(p.view)) || (f.n && memcmp(f.view, a.ubo[0], sizeof(f.view)))) {
        LJ_NO(LJN_BIND, 3);
    }
    if (!p.own[0] || p.own[1] < (p.kind == LJ_CUBE ? 27u : 9u) * 16u || (f.n && (!f.own[0] || f.own[1] < 6u * 16u))) {
        LJ_NO(LJN_BIND, 4);
    }
    if (p.z != hz || (f.n && f.z != hz)) {
        LJ_NO(LJN_BIND, 5);
    }
    if (p.normals != hn) {
        LJ_NO(LJN_BIND, 6);
    }
    const uint32_t map = lj_slot(p.map), pic = f.n ? lj_slot(f.map) : map;
    if (!map || !pic || map == mask || pic == mask || lj_into(a.rt, map) || lj_into(a.rt, pic) || a.rt->depth.tex == map || a.rt->depth.tex == pic) {
        LJ_NO(LJN_BIND, 7);
    }
    const LjPass *const all[3] = {&v, &p, &f};
    for (uint32_t i = 0; i < 3u; i++) {
        if (all[i]->n && memcmp(all[i]->vp, a.vp, sizeof(a.vp))) {
            LJ_NO(LJN_STATE, 8);
        }
        /* Where the mask was not cleared, something older would have stayed in it. */
        if (all[i]->n && (memcmp(all[i]->at, p.at, sizeof(p.at)) || p.at[0] < clear[0] || p.at[1] < clear[1] || p.at[2] > clear[2] || p.at[3] > clear[3])) {
            LJ_NO(LJN_STATE, 10);
        }
    }
    uint32_t s0[2], s1[2];
    if (!lj_size(mask, s0) || !lj_size(a.rt->color[0].tex, s1) || memcmp(s0, s1, sizeof(s0))) {
        LJ_NO(LJN_STATE, 9);
    }
    /* Numbers. The light's own row says two things more: it has no channel of baked shadows (words 0 to 3 are 0). To a lamp that has one the engine gives a projection for each thing that moves, through the very same passes and
       shaders, and round that thing alone; without one the map is the whole lamp's, and its passes cover all that it lights. */
    const uint32_t row = lj_row(a.fs, &a);
    if (row != 0xFAA1u && row != 0xFAA2u) {
        LJ_NO(LJN_WORDS, 1);
    }
    uint32_t bits[4];
    float x[4], y[4], eye[4];
    if (!lj_vec(a.ubo[1], 2, bits) || !bits[1]) { /* without them the light takes no shadow */
        LJ_NO(LJN_WORDS, 2);
    }
    if (p.kind == LJ_SPOT && (!lj_vec(p.own, 2, x) || !lj_vec(p.own, 8, y) || x[1] != 1.0f || x[3] != 0.0f || y[3] == 0.0f)) { /* no sharpening, no plane it fades at, the lamp's place and not a direction */
        LJ_NO(LJN_WORDS, 3);
    }
    if (f.n) {
        if (!lj_vec(f.own, 0, x) || !lj_vec(f.own, 5, y) || !(x[2] > 0.0f) || y[2] != 0.0f) { /* a spot's picture */
            LJ_NO(LJN_WORDS, 4);
        }
        /* It fades with the distance from the eye, from 0.8 of y[0] on: no part of the lamp may lie there. */
        if (!lj_vec(a.ubo[1], 3, x) || !lj_vec(a.ubo[0], 67, eye) || !(x[3] > 0.0f) ||
            !(sqrtf((x[0] - eye[0]) * (x[0] - eye[0]) + (x[1] - eye[1]) * (x[1] - eye[1]) + (x[2] - eye[2]) * (x[2] - eye[2])) + 1.0f / x[3] < 0.79f * y[0])) {
            LJ_NO(LJN_WORDS, 5);
        }
    }
    const NvnShader *const sh = lj_module(3u * o + (p.kind == LJ_CUBE ? 2u : f.n ? 1u : 0u), a.fs->key, id);
    if (!sh) {
        return LJN_LOAD;
    }
    /* Good: what is to come, by its record. */
    g_lj.n = g_lj.i = 0;
    g_lj.keep = (on & LJB_KEEP) != 0u;
    for (uint32_t i = 0; i < 3u && !g_lj.keep; i++) {
        if (all[i]->n) {
            g_lj.rec[g_lj.n++] = q->records + all[i]->n;
        }
    }
    g_lj.rec[g_lj.n++] = q->records + *far_;
    g_lj_rec = g_lj.rec[0];
    g_lj.light = a.fs;
    g_lj.sh = sh;
    g_lj.view = a.ubo[0][0];
    g_lj.lamp = a.ubo[1][0];
    g_lj.ubo[0] = lj_extents(p.own);
    g_lj.ubo[1] = lj_extents(f.n ? f.own : p.own);
    g_lj.tex[0] = p.map;
    g_lj.tex[1] = f.n ? f.map : p.map;
    g_o2n_lj_n[p.kind == LJ_CUBE ? LJN_CUBE : f.n ? LJN_FUNC : LJN_SPOT]++;
    return 0;
}

/* It cannot be, and was: the passes are gone already. Nothing more is left out until the next boot. */
static void lj_broke(void)
{
    g_lj_rec = ~0ull;
    g_o2n_lj_on = 0;
    if (!g_o2n_lj_n[LJN_BROKE]++) {
        O2N_ERR("NVN: gpu_lamp_join: the light behind a lamp's shadow was not the one the list had: off");
    }
}

/* fill_draw, for the engine's quad that clears a target to 1 1 1 1: true: it is a lamp's shadow mask, and nobody will need it. */
static __attribute__((noinline)) bool lj_clear(NvnQueueHost *q)
{
    const uint32_t on = g_o2n_lj_on, mask = q->rs.last_rt.color[0].tex;
    const NvnTexHost *h = nvn_tex_host(mask);
    g_lj_stale = g_lj_stale == mask ? 0u : g_lj_stale;
    g_lj_half = g_lj_half == mask ? 0u : g_lj_half;
    if (!(on & (LJB_SPOT | LJB_CUBE)) || q != &g_nvn.queues[0] || !h || h->format != 0x9Au) {
        return false;
    }
    if (g_lj_rec != ~0ull) { /* the light of the lamp before has not come */
        lj_broke();
        return false;
    }
    const uint64_t t = armGetSystemTick();
    uint32_t id = 0, far_ = 0;
    uint64_t key = 0;
    const uint32_t no = lj_look(q, on, &id, &far_, &key);
    g_o2n_lj_n[LJN_ASKED]++;
    g_o2n_lj_n[LJN_RECS] += far_;
    g_o2n_lj_n[LJN_TICKS] += (uint32_t)(armGetSystemTick() - t);
    if (no) {
        g_o2n_lj_n[no]++;
        g_o2n_lj_why[no] = id;
        g_o2n_lj_key[0] = (uint32_t)(key >> 32);
        g_o2n_lj_key[1] = (uint32_t)key;
        return false;
    }
    if (g_lj.keep) {
        return false;
    }
    g_lj_stale = mask;
    o2n_cs_reset(&g_cs); /* the mask was not cleared: no later clear is a repeat of this one */
    g_o2n_lj_n[LJN_LEFT]++;
    return true;
}

/* The draw whose record is the next one foreseen (g_lj_rec): true: one of the passes, left out; false: the light, which goes out joined. */
static __attribute__((noinline)) bool lj_pass(NvnQueueHost *q)
{
    const NvnReplayState *rs = &q->rs;
    const uint64_t(*u)[2] = rs->ubo[NVN_STAGE_FRAGMENT];
    if (++g_lj.i < g_lj.n) {
        g_lj_rec = g_lj.rec[g_lj.i];
        g_o2n_lj_n[LJN_LEFT]++;
        return true;
    }
    g_lj_rec = ~0ull;
    if (stage_shader(rs, DkStage_Fragment) != g_lj.light || u[0][0] != g_lj.view || u[1][0] != g_lj.lamp || rs->unshown) {
        lj_broke();
        return false;
    }
    g_lj_now = q->records;
    return false;
}

/* Bindings of the pixel stage beside the game's, in the bind cache's books: whoever wants something else there sends it. */
static void lj_put(NvnQueueHost *q, uint32_t ub, const DkBufExtents *u, uint32_t tb, const DkResHandle *t, uint32_t n)
{
    const uint32_t qi = (uint32_t)(q - g_nvn.queues);
    dkCmdBufBindUniformBuffers(q->cb, DkStage_Fragment, ub, u, n);
    dkCmdBufBindTextures(q->cb, DkStage_Fragment, tb, t, n);
    for (uint32_t i = 0; qi < NVN_MAX_QUEUES && i < n; i++) {
        StageBinds *const have = &g_bc[qi][DkStage_Fragment];
        have->ubo[ub + i] = u[i];
        have->ubo_m |= 1u << (ub + i);
        have->tex[tb + i] = t[i];
        have->tex_m |= 1u << (tb + i);
    }
    q->rs.dirty |= NVN_DIRTY_GFX;
}

/* fsp_plan, the light whose passes were left out: its joined module, and what they had bound. */
static __attribute__((noinline)) const NvnShader *lj_light(NvnQueueHost *q)
{
    lj_put(q, 4, g_lj.ubo, 10, g_lj.tex, g_lj.sh->key >> 48 == 0xFAC1u ? 2u : 1u);
    return g_lj.sh;
}

/* From a projection of the sun's on: is the first to read its mask a light for people alone? 0 yes, and g_ljp has what the projections need of it; else why not (LJN_PNO). */
static uint32_t lj_sun(const NvnQueueHost *q, uint32_t mask, uint32_t *far_)
{
    const NvnReplayState *rs = &q->rs;
    LjSee a;
    lj_here(rs, &a);
    float vp[4];
    memcpy(vp, a.vp, sizeof(vp));
    Ahead at = {.c = g_lj_next, .end = g_walk_end, .e = g_walk_next, .list = g_walk_next ? g_sub_i : g_sub_n};
    for (;;) {
        const uint32_t *r = *far_ < LJ_FAR ? ahead_next(&at) : NULL;
        if (!r) {
            return 1;
        }
        ++*far_;
        const uint32_t s = lj_step(&a, r[0], r + 2, r[1] - 8u);
        if (s == 2u) {
            return 2;
        }
        if (!s) {
            continue;
        }
        if (a.odd) {
            return 2;
        }
        if (a.fs && a.fs->lj == LJ_SUNL) {
            break;
        }
        if (lj_into(a.rt, mask) ? !a.fs || a.fs->lj != LJ_SUNP : !lj_volumes(a.rt) || lj_reads(&a, mask)) {
            return 3; /* the sun without channels is one of those who read it; anybody else could draw into the channel picture or the G-buffer, which the projections are about to read as the light will */
        }
    }
    uint32_t hm, hc, hb, s0[2], s1[2], s2[2];
    if (a.stages || a.rt->ncolor != 1u || a.rt->color[0].tex == g_gbm.tex || !lj_handle(a.fs, 9, &a, &hm) || !lj_handle(a.fs, 0, &a, &hc) || !lj_handle(a.fs, 2, &a, &hb) || lj_slot(hm) != mask || lj_slot(hb) != g_gbm.tex) {
        return 4;
    }
    if (memcmp(a.ubo[0], rs->ubo[NVN_STAGE_FRAGMENT][1], sizeof(a.ubo[0])) || a.ubo[0][1] < LJ_VIEW_BYTES || !a.ubo[1][0] || a.ubo[1][1] < 8u * 16u || memcmp(vp, a.vp, sizeof(vp))) {
        return 5;
    }
    const uint32_t to = lj_slot(hc);
    if (!to || to == mask || to == a.rt->depth.tex || lj_into(a.rt, to) || !lj_size(mask, s0) || !lj_size(a.rt->color[0].tex, s1) || !lj_size(to, s2) || memcmp(s0, s1, sizeof(s0)) || memcmp(s0, s2, sizeof(s0))) {
        return 6;
    }
    uint32_t bits[4];
    float x[4];
    if (!lj_vec(a.ubo[1], 2, bits) || !lj_vec(a.ubo[1], 6, x)) {
        return 7;
    }
    if (bits[2] & 1u) {
        return 8;
    }
    if (!(x[3] >= 0.0f && x[3] < 0.07f)) {
        return 9; /* so wide a light reaches surfaces that look away, where the new form has 0 */
    }
    const uint32_t row = lj_row(a.fs, &a);
    if (row != 0xFAA1u && row != 0xFAA2u) {
        return 10;
    }
    g_ljp.light = lj_extents(a.ubo[1]);
    g_ljp.channels = hc;
    return 0;
}

/* fsp_plan, a projection of the sun's: its form for people when the light that comes is theirs alone, else NULL. */
static __attribute__((noinline)) const NvnShader *lj_people(NvnQueueHost *q, const NvnShader *f)
{
    const NvnReplayState *rs = &q->rs;
    const uint64_t *view = rs->ubo[NVN_STAGE_FRAGMENT][1];
    const uint32_t mask = rs->last_rt.ncolor == 1u ? rs->last_rt.color[0].tex : 0u;
    uint32_t id = 0, far_ = 0;
    if (!mask || q != &g_nvn.queues[0] || rs->unshown || !g_gbm.tex || !g_gbm.ok || g_gbm.tex == mask || ddv_running()) {
        return NULL;
    }
    if (q->records - g_ljp.from >= g_ljp.span || g_ljp.mask != mask || memcmp(g_ljp.view, view, sizeof(g_ljp.view)) || memcmp(&g_ljp.vp, &rs->vp[0], sizeof(g_ljp.vp))) {
        const uint64_t now = g_presents_seen + 1u;
        if (now < g_ljp.rest && (now & 7u) && now - g_ljp.yes_at > 1u) { /* a look goes over 200 records, and nearly everywhere the sun is the world's */
            return NULL;
        }
        const uint64_t t = armGetSystemTick();
        id = lj_sun(q, mask, &far_);
        g_ljp.from = q->records;
        g_ljp.span = far_; /* up to the light, or as far as could be seen */
        g_ljp.mask = mask;
        memcpy(g_ljp.view, view, sizeof(g_ljp.view));
        g_ljp.vp = rs->vp[0];
        g_ljp.yes = !id;
        g_ljp.yes_at = id ? g_ljp.yes_at : now;
        g_ljp.rest = id == 3u || id == 8u || id == 9u ? (now | 7u) + 1u : g_ljp.rest; /* it stays so for long; another no may be gone in the next frame */
        g_ljp.waited = false;
        g_o2n_lj_n[LJN_PASKED]++;
        g_o2n_lj_n[LJN_RECS] += far_;
        g_o2n_lj_n[LJN_TICKS] += (uint32_t)(armGetSystemTick() - t);
        g_o2n_lj_n[LJN_PNO] += id != 0u;
        g_o2n_lj_why[LJN_PNO] = id ? id : g_o2n_lj_why[LJN_PNO];
    }
    if (!g_ljp.yes) {
        return NULL;
    }
    LjSee a;
    lj_here(rs, &a);
    uint32_t row = lj_row(f, &a), hb = 0; /* the projection's own row of shaders.mats: only while it reads the B that is watched (as fsm_pick) */
    row = lj_handle(f, 1, &a, &hb) && lj_slot(hb) == g_gbm.tex ? row : 0u;
    const NvnShader *sh = row == 0xFAE1u || row == 0xFAE3u ? lj_module(6, f->key, &id) : NULL;
    const bool again = g_ljp.counted == q->records;
    g_ljp.counted = q->records;
    if (!sh) {
        g_o2n_lj_n[LJN_PNO] += !again;
        g_o2n_lj_why[LJN_PNO] = row == 0xFAE1u || row == 0xFAE3u ? 12u : 11u;
        return NULL;
    }
    if (!g_ljp.waited) { /* the projection may be the first of the frame to read the channel picture; the engine's own barrier stood in front of its light */
        g_ljp.waited = true;
        dkCmdBufBarrier(q->cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
    }
    lj_put(q, 4, &g_ljp.light, 5, &g_ljp.channels, 1);
    g_lj_half = mask;
    g_o2n_lj_n[LJN_PEOPLE] += !again;
    return sh;
}

/* LJB_WATCH, a test's: a draw (its pixel shader) or a dispatch while a mask holds what is left of the lamp before, or the people's shadow alone: does it read it? */
static __attribute__((noinline)) void lj_watch(const NvnQueueHost *q, const NvnShader *s, uint32_t ns)
{
    if (!(g_lj_stale | g_lj_half) || q->records == g_lj_now) { /* the joined light's table still names it */
        return;
    }
    if (ns == NVN_STAGE_FRAGMENT) { /* somebody else's picture from here on */
        g_lj_stale = g_lj_stale && lj_into(&q->rs.last_rt, g_lj_stale) ? 0u : g_lj_stale;
        g_lj_half = g_lj_half && !(s && s->lj == LJ_SUNP) && lj_into(&q->rs.last_rt, g_lj_half) ? 0u : g_lj_half;
    }
    for (uint32_t k = 0; s && k < s->nc2tex; k++) {
        const uint32_t tex = lj_slot(c2tex_handle(&q->rs, ns, &s->c2tex[k]));
        if (tex && (tex == g_lj_stale || (tex == g_lj_half && q->records != g_ljp.from + g_ljp.span))) { /* span: up to the light it was made for */
            g_o2n_lj_n[LJN_READ]++;
            g_o2n_lj_key[0] = (uint32_t)(s->key >> 32);
            g_o2n_lj_key[1] = (uint32_t)s->key;
            return;
        }
    }
}
