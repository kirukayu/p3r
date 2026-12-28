/*
 * P3R fork (sf368), people drawn once more. Part of nvn_dk.c. Service thread. notes/framegen/people/README.md
 *
 * Frame generation shows people between two poses of theirs (sf352). Until now the picture was taken apart for it: every texel of somebody was sent on its way and what they left open was guessed. Close to the camera, where somebody grows and turns from frame to frame, the
 * guesses stood beside them as crumbs and as a second outline (film s.left, exp472).
 *
 * The game draws whoever moves once more itself, into its velocity buffer, by where every vertex is now and where it was in the last frame. So its vertex shaders leave both here (people_vs.py), and the same triangles go out twice more from there, with nothing to be skinned
 * again: half way between the two poses into the frame's own picture, and at the newest one, by the next frame's camera, into the picture made of it. Their outline is their mesh's then, and what they cover and uncover is known.
 *
 * Whoever cannot be drawn so (a shader the pack has no form of, no room) stays as the frame has them. Their draws write only the motion into the velocity buffer and not the two numbers behind it: by those the upscaler's first pass tells
 * who is who.
 */

#define PE_DRAWS 192u /* (less than 255: o2n_people_send counts them in bytes) */
#define PE_SETS 64u
#define PE_VERTS 131072u /* a frame */
#define PE_HALF (PE_VERTS * 24u)
#define PE_VS 0x57C0000000000000ull /* and the low 48 bits of the game's key */
#define PE_VS_ONCE 0x57C1000000000000ull /* (sf485) the same, and the last place comes out of the last list */
#define PE_FAR 150.0f /* the world's units (centimetres) a frame: whoever went farther was put there */
enum { PEN_DRAWS, PEN_SETS, PEN_VERTS, PEN_IDX, PEN_SHADER, PEN_SHAPE, PEN_ROOM, PEN_FADES, PEN_OWN, PEN_MADE, PEN_SENT, PEN_PUT, PEN_UNREAD, PEN_KIN, PEN_BIG, PEN_N };
volatile uint32_t g_o2n_pe_on;       /* a test's switch */
volatile uint32_t g_o2n_pe_faint = 12u; /* (sf481) of whom so many hundredths are left and fewer: not drawn once more; 0: a test: everybody is */
volatile uint32_t g_o2n_pe_fainted;     /* draws left out for it */
volatile uint32_t g_o2n_pe_faint_s = 50u; /* (sf487) the same while the camera stands */
volatile uint32_t g_o2n_pe_n[PEN_N]; /* the last frame: draws, whose they are, vertices, indices; since the start, left out: no form of the shader, another kind of draw, no room; [7] draws of whoever fades; own pictures, made ones, draws sent; put somewhere else; left out: a fade word not to be read, or next to nothing of them; [13] whose vertices lie with those of the same mesh through another shader */
volatile uint32_t g_o2n_pe_big = 1500u; /* (sf386) a thing whose radius is more than this (centimetres; 0: any) is not drawn once more: the walls of the hall before Tartarus move, 130 to 780 metres of them, and cost 1.1 ms there for nothing anybody could see (exp490). People have one metre, the largest shadows ten */
volatile uint32_t g_o2n_pe_r[PE_SETS]; /* the radius of whose they are, by their number in the frame; of what was left out for it at the last number */
volatile uint32_t g_o2n_pe_why[16];  /* what kept a draw out of the list as "another kind", a count a reason (pe_take) */
volatile uint32_t g_o2n_pe_key[2];   /* the last vertex shader the pack has no form of */
typedef struct {
    uint64_t vb, prim, vs;
    uint32_t at, verts;
    float way[3]; /* how far the whole of them went in the last frame */
    float bent[3]; /* (sf460) what that way leaves out, gone straight: way_bend */
    float pos[3]; /* where they stand */
    float share;  /* how much of them there is; less than 1: they fade before the camera (notes/fade) */
    bool put;     /* they were put somewhere else */
    bool cut;     /* their shader leaves parts of them out by a texture */
    bool paler;   /* there was another share of them in the last frame, or it is not all of them now: the last picture's colours are not theirs */
    bool turns;   /* (sf469) its axes are known, now and a frame ago ... */
    uint8_t on;   /* ... the number of whoever carries it, 0xFF: nobody (pe_roots) ... */
    uint8_t was;  /* ... its number in the last frame's list, 0xFF: it was not there ... */
    float r1[9], r0[9]; /* ... and the axes (rows, a unit long) */
} PeSet;
typedef struct {
    uint64_t ib;
    uint64_t cond; /* the pair of reports its velocity draw went out under; 0: none */
    uint32_t count;
    int32_t base;
    DkRasterizerState rast;
    uint8_t wide, set;
} PeDraw;
static struct {
    uint64_t frame; /* the present + 1 it is of */
    uint32_t n, sets, verts, idx, half;
    uint32_t step, step_was; /* (sf460) the refreshes their last way took, and the one before; 0: not known */
    PeSet set[PE_SETS];
    PeDraw d[PE_DRAWS];
    DkMemBlock mem;
    bool tried;
} g_pe;
static struct {
    uint64_t vb; /* the mesh alone: the numbers of a thing lie somewhere else in every frame */
    float share;
    float pos[3], way[3]; /* (sf460) */
    bool put, turns;
    uint32_t at, verts; /* (sf469) its vertices, in the other half of the memory */
    uint64_t vs;        /* (sf485) */
    float r0[9];        /* its axes in the frame before */
} g_pe_was[PE_SETS]; /* the last frame's */
static uint32_t g_pe_was_n;

/* (sf485) By the bones once, not twice (S/late/put_once.py). */
volatile uint32_t g_o2n_pe_once = 1u; /* a test's switch */
volatile uint32_t g_o2n_pe_once_n[6]; /* since the start: draws so; not: the camera has jumped, not in the last list, no such form; lists; those whose camera goes on */
static DkMemBlock g_pe_stamp;         /* eight times 256 bytes: the number of a list and of the one before, for its shaders */
static volatile uint32_t *g_pe_stamps;
static uint32_t g_pe_no;              /* the list's number */
static bool g_pe_goes_on;             /* the last frame's matrix, as this frame's camera has it, is the one that frame had */
static struct {
    uint64_t frame;
    uint32_t m[19]; /* the view's numbers 0 to 3 and 70: the matrix and where it counts from */
} g_pe_vp;
static struct {
    uint64_t ib;
    uint32_t count, set;
    int32_t base;
} g_pe_dwas[PE_DRAWS]; /* the last list's draws */
static uint32_t g_pe_dwas_n, g_pe_dwas_at;

/* (sf460) A way that bends (S/late/put_bend.py): after was, in h1 refreshes, came is, in h2. Through the three places goes one curve; at a share f of the last way it is at f * is - f (1 - f) * e. Never more than who has stopped stands. */
volatile uint32_t g_o2n_ah_bend = 15u; /* a test's switch: 1 people, 2 the camera; (sf469) 4 turns are gone through as turns, 8 arms and legs along their own bend */
volatile uint32_t g_o2n_ah_bent[4];   /* since the start: things of a frame's list with a way before the last, and without; pictures made with the camera's bend, and without */
static void way_bend(const double was[3], double h1, const double is[3], double h2, double e[3])
{
    const double q = h2 / h1, w = h2 / (h1 + h2);
    double m = 0.0, a = 0.0;
    for (uint32_t i = 0; i < 3u; i++) {
        e[i] = is[i] - was[i] * q;
        m += e[i] * e[i];
        a += is[i] * is[i];
    }
    const double k = m > a ? w * sqrt(a / m) : w;
    for (uint32_t i = 0; i < 3u; i++) {
        e[i] *= k;
    }
}
/* (sf469) Whoever turns goes round (S/late/put_arc.py). Everything here is as the game has its matrices: a row vector times them. */
volatile uint32_t g_o2n_pe_arc[8]; /* since the start: things of all lists; carried by somebody; turned by 3 degrees and more, by 20, by 45; there in the last frame's list with their vertices; the most degrees a frame; lists */
volatile float g_o2n_pe_show;      /* a test's: whoever's vertices are known from three frames stands so far to the right of where he is */
static float g_pe_own, g_pe_body; /* where between their poses the next picture has them: 0 at the last one, -1 at the one before; and how much of their way the whole of them is farther */
void o2n_people_at(float own, float body)
{
    g_pe_own = own;
    g_pe_body = body;
}

/* A thing's axes, a unit long. */
static bool pe_axes(const float *m, float o[9])
{
    for (uint32_t i = 0; i < 3u; i++) {
        const float *const r = m + 4u * i;
        const float l = r[0] * r[0] + r[1] * r[1] + r[2] * r[2];
        if (!(l > 1e-8f && l < 1e8f)) {
            return false;
        }
        const float k = 1.0f / __builtin_sqrtf(l);
        for (uint32_t c = 0; c < 3u; c++) {
            o[3u * i + c] = r[c] * k;
        }
    }
    for (uint32_t i = 0; i < 3u; i++) {
        const float *const a = o + 3u * i, *const b = o + 3u * ((i + 1u) % 3u);
        const float d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
        if (!(d < 0.01f && d > -0.01f)) { /* pulled out of shape */
            return false;
        }
    }
    return true;
}

static void m3_mul(const double *a, const double *b, double *o)
{
    for (uint32_t i = 0; i < 9u; i++) {
        const double *const r = a + i / 3u * 3u, *const c = b + i % 3u;
        o[i] = r[0] * c[0] + r[1] * c[3] + r[2] * c[6];
    }
}
/* a's transpose times b, a times b's: for axes, the one there is from the one frame to the other, and the one in the other's */
static void m3_from(const float *a, const float *b, double *o)
{
    for (uint32_t i = 0; i < 9u; i++) {
        const float *const r = a + i / 3u, *const c = b + i % 3u;
        o[i] = (double)r[0] * c[0] + (double)r[3] * c[3] + (double)r[6] * c[6];
    }
}
static void m3_in(const float *a, const float *b, double *o)
{
    for (uint32_t i = 0; i < 9u; i++) {
        const float *const r = a + i / 3u * 3u, *const c = b + i % 3u * 3u;
        o[i] = (double)r[0] * c[0] + (double)r[1] * c[1] + (double)r[2] * c[2];
    }
}

/* No mirror lies between the two. */
static bool pe_sound(const float *a, const float *b)
{
    double d[9];
    m3_from(a, b, d);
    return d[0] * (d[4] * d[8] - d[5] * d[7]) - d[1] * (d[3] * d[8] - d[5] * d[6]) + d[2] * (d[3] * d[7] - d[4] * d[6]) > 0.5;
}

/* A part f of a turn, about its own axis. */
static void turn_part(const double *d, double f, double *o)
{
    double v[3] = {(d[7] - d[5]) * 0.5, (d[2] - d[6]) * 0.5, (d[3] - d[1]) * 0.5};
    const double c = (d[0] + d[4] + d[8] - 1.0) * 0.5, s = sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]), a = atan2(s, c) * f;
    if (s > 1e-3 || c > 0.0) {
        const double k = s > 1e-12 ? 1.0 / s : 0.0;
        for (uint32_t i = 0; i < 3u; i++) {
            v[i] *= k;
        }
    } else { /* right about: the axis is what stays */
        const uint32_t k = d[0] > d[4] ? d[0] > d[8] ? 0u : 2u : d[4] > d[8] ? 1u : 2u;
        const double l = v[k] < 0.0 ? -sqrt((d[4u * k] + 1.0) * 0.5) : sqrt((d[4u * k] + 1.0) * 0.5);
        for (uint32_t i = 0; i < 3u; i++) {
            v[i] = i == k ? l : (d[3u * i + k] + d[3u * k + i]) * 0.25 / l;
        }
    }
    const double w = sin(a), u = 1.0 - cos(a), x = v[0], y = v[1], z = v[2];
    o[0] = 1.0 + u * (x * x - 1.0);
    o[1] = u * x * y - w * z;
    o[2] = u * x * z + w * y;
    o[3] = u * x * y + w * z;
    o[4] = 1.0 + u * (y * y - 1.0);
    o[5] = u * y * z - w * x;
    o[6] = u * x * z - w * y;
    o[7] = u * y * z + w * x;
    o[8] = 1.0 + u * (z * z - 1.0);
}

/* By how many degrees it turned about itself in the frame. */
static float pe_turned(const PeSet *s)
{
    double d[9];
    if (!s->turns) {
        return 0.0f;
    }
    m3_from(s->r0, s->r1, d);
    const double c = (d[0] + d[4] + d[8] - 1.0) * 0.5;
    return (float)(acos(c > 1.0 ? 1.0 : c < -1.0 ? -1.0 : c) * 57.29577951308232);
}

/* Its vertices are in the last frame's list, as many of them. */
static bool pe_known(const PeSet *s)
{
    return s->was != 0xFFu && s->was < g_pe_was_n && g_pe_was[s->was].verts == s->verts && g_pe.step && g_pe.step_was;
}

/* Who carries whom: hair, a bag, a weapon have their own middle, at a head or a hand, and somebody's foot stands under it. Had it only gone and turned with him it would be about where it is. */
static void pe_roots(void)
{
    static uint64_t of;
    static uint32_t n;
    if (of == g_pe.frame && n == g_pe.sets) {
        return;
    }
    of = g_pe.frame;
    n = g_pe.sets;
    g_o2n_pe_arc[7]++;
    for (uint32_t i = 0; i < g_pe.sets; i++) {
        PeSet *const s = &g_pe.set[i];
        float best = 3e38f;
        s->on = 0xFFu;
        for (uint32_t k = 0; k < g_pe.sets && s->turns && !s->put; k++) {
            const PeSet *const o = &g_pe.set[k];
            const float x = s->pos[0] - o->pos[0], y = s->pos[1] - o->pos[1], z = s->pos[2] - o->pos[2];
            if (k == i || !o->turns || o->put || !(z > 40.0f && z < 230.0f) || !(x * x + y * y < 3600.0f)) {
                continue;
            }
            const float b[3] = {x - s->way[0] + o->way[0], y - s->way[1] + o->way[1], z - s->way[2] + o->way[2]}; /* from the one to the other a frame ago */
            float l[3], off = 0.0f, went = 0.0f, way = 0.0f;
            for (uint32_t c = 0; c < 3u; c++) {
                l[c] = b[0] * o->r0[3u * c] + b[1] * o->r0[3u * c + 1u] + b[2] * o->r0[3u * c + 2u];
            }
            for (uint32_t c = 0; c < 3u; c++) {
                const float to = l[0] * o->r1[c] + l[1] * o->r1[3u + c] + l[2] * o->r1[6u + c] + o->pos[c], e = to - s->pos[c], g = to - s->pos[c] + s->way[c];
                off += e * e;
                went += g * g;
                way += s->way[c] * s->way[c];
            }
            const float reach = 8.0f + 0.6f * __builtin_sqrtf(went > way ? went : way);
            if (off < best && off < reach * reach) {
                best = off;
                s->on = (uint8_t)k;
            }
        }
        const float turned = pe_turned(s);
        g_o2n_pe_arc[0]++;
        g_o2n_pe_arc[1] += s->on != 0xFFu;
        g_o2n_pe_arc[2] += turned >= 3.0f;
        g_o2n_pe_arc[3] += turned >= 20.0f;
        g_o2n_pe_arc[4] += turned >= 45.0f;
        g_o2n_pe_arc[5] += pe_known(s);
        g_o2n_pe_arc[6] = turned > (float)g_o2n_pe_arc[6] ? (uint32_t)turned : g_o2n_pe_arc[6];
    }
    for (uint32_t i = 0; i < g_pe.sets; i++) { /* whoever is carried carries nobody (its foot lies lower each time: this comes to an end) */
        PeSet *const s = &g_pe.set[i];
        while (s->on != 0xFFu && g_pe.set[s->on].on != 0xFFu) {
            s->on = g_pe.set[s->on].on;
        }
    }
}

/* Where a thing's middle is and how it stands, at a share of its last way: own: its pose's, body: how much farther the whole of it is. False: it stands as the vertices themselves have it (turn is not written). */
static bool pe_place(const PeSet *s, float own, float body, double turn[9], double at[3])
{
    const bool arc = (g_o2n_ah_bend & 4u) && s->turns && !s->put;
    const PeSet *const o = arc && s->on != 0xFFu ? &g_pe.set[s->on] : s;
    const double go = (double)own + body, bend = (g_o2n_ah_bend & 1u) && go < 0.0 && go > -1.0 ? go * (go + 1.0) : 0.0; /* (sf460) nothing at both poses, a quarter off the straight way's middle */
    double d[9], part[9], base[9];
    for (uint32_t k = 0; k < 3u; k++) {
        at[k] = o->pos[k] + (o->put ? 0.0 : o->way[k] * go + o->bent[k] * bend);
    }
    if (!arc || (o == s && !memcmp(s->r0, s->r1, sizeof(s->r0)))) {
        return false;
    }
    m3_from(o->r0, o->r1, d);
    turn_part(d, 1.0 + own, part);
    for (uint32_t i = 0; i < 9u; i++) {
        d[i] = o->r0[i];
    }
    m3_mul(d, part, base);
    if (o == s) {
        memcpy(turn, base, sizeof(base));
        return true;
    }
    /* What is carried: how it stands and where it is in the frame of whoever carries it, now and a frame ago; and its way there bends as his own vertices' do. */
    double l0[9], l1[9], l[9], q[3][3] = {{0.0}}, e[3] = {0.0, 0.0, 0.0};
    m3_in(s->r0, o->r0, l0);
    m3_in(s->r1, o->r1, l1);
    for (uint32_t i = 0; i < 9u; i++) {
        const double *const r = l0 + i / 3u, *const c = l1 + i % 3u;
        d[i] = r[0] * c[0] + r[3] * c[3] + r[6] * c[6];
    }
    turn_part(d, 1.0 + own, part);
    m3_mul(l0, part, l);
    m3_mul(l, base, turn);
    const bool three = (g_o2n_ah_bend & 8u) && pe_known(s) && pe_known(o) && g_pe_was[o->was].turns;
    for (uint32_t c = 0; c < 3u; c++) {
        for (uint32_t k = 0; k < 3u; k++) {
            const double now = (double)s->pos[k] - o->pos[k];
            q[0][c] += now * o->r1[3u * c + k];
            q[1][c] += (now - s->way[k] + o->way[k]) * o->r0[3u * c + k];
            q[2][c] += three ? ((double)g_pe_was[s->was].pos[k] - g_pe_was[s->was].way[k] - g_pe_was[o->was].pos[k] + g_pe_was[o->was].way[k]) * g_pe_was[o->was].r0[3u * c + k] : 0.0;
        }
    }
    if (three && own < 0.0f && own > -1.0f) {
        const double was[3] = {q[1][0] - q[2][0], q[1][1] - q[2][1], q[1][2] - q[2][2]}, is[3] = {q[0][0] - q[1][0], q[0][1] - q[1][1], q[0][2] - q[1][2]};
        way_bend(was, g_pe.step_was, is, g_pe.step, e);
    }
    for (uint32_t c = 0; c < 3u; c++) {
        const double x = q[0][c] + (q[0][c] - q[1][c]) * own + e[c] * own * (own + 1.0);
        for (uint32_t k = 0; k < 3u; k++) {
            at[k] += x * base[3u * c + k];
        }
    }
    return true;
}
static uint8_t g_pe_go;     /* this frame's are to be kept */
static uint8_t g_pe_masked; /* the channels behind the motion are shut for the draw that goes out */
static uint32_t g_pe_set;

void o2n_nvn_set_framegen_people(uint32_t mode)
{
    g_pe_set = mode <= 2u ? mode : 0u;
    g_o2n_pe_on = g_pe_set == 1u;
}

static bool pe_memory(void)
{
    if (!g_pe.tried) {
        g_pe.tried = true;
        DkMemBlockMaker mm;
        dkMemBlockMakerDefaults(&mm, g_nvn.dev, (2u * PE_HALF + DK_MEMBLOCK_ALIGNMENT - 1u) & ~(DK_MEMBLOCK_ALIGNMENT - 1u));
        mm.flags = DkMemBlockFlags_GpuCached;
        g_pe.mem = memblock_create(&mm);
        if (!g_pe.mem) {
            O2N_ERR("NVN: gpu_framegen drawn: no memory; people stay as the frames have them");
        }
        dkMemBlockMakerDefaults(&mm, g_nvn.dev, DK_MEMBLOCK_ALIGNMENT); /* (sf485) */
        mm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
        g_pe_stamp = g_pe.mem ? memblock_create(&mm) : NULL;
        g_pe_stamps = g_pe_stamp ? (volatile uint32_t *)dkMemBlockGetCpuAddr(g_pe_stamp) : NULL;
        for (uint32_t i = 0; g_pe_stamps && i < 8u * 64u; i++) {
            g_pe_stamps[i] = 0;
        }
    }
    return g_pe.mem != NULL;
}

/* (sf492) Two bodies apart from each other within five metres of the camera, along the floor: the hero and somebody whose sign may be close to it. */
#define PE_CLOSE 500.0f
static void pe_near(void)
{
    const float *one = NULL;
    for (uint32_t i = 0; i < g_pe.sets; i++) {
        const float *const p = g_pe.set[i].pos;
        const float x = p[0] - g_cam_eye[0], y = p[1] - g_cam_eye[1];
        if (!(x * x + y * y < PE_CLOSE * PE_CLOSE)) {
            continue;
        }
        if (!one) {
            one = p;
        } else {
            const float a = p[0] - one[0], b = p[1] - one[1];
            if (a * a + b * b > 60.0f * 60.0f) {
                g_fade_near = g_presents_seen + 1u;
                g_o2n_fade_near_n++;
                return;
            }
        }
    }
}

/* At a present: whether the next frame's are kept. */
static void pe_present(void)
{
    g_pe_go = g_pe_set && g_o2n_pe_on && g_o2n_fg_on && g_o2n_fg_ahead && g_o2n_fg_late && o2n_people_ready() && pe_memory();
    if (g_pe.frame == g_presents_seen || g_pe.frame == g_presents_seen + 1u) { /* the frame that has just gone out */
        g_o2n_pe_n[PEN_DRAWS] = g_pe.n;
        g_o2n_pe_n[PEN_SETS] = g_pe.sets;
        g_o2n_pe_n[PEN_VERTS] = g_pe.verts;
        g_o2n_pe_n[PEN_IDX] = g_pe.idx;
        pe_near(); /* (sf492) */
    }
}

/* The game's velocity pass: one colour target of that format, the scene's depth tested and not written. */
static bool pe_pass(const NvnReplayState *rs)
{
    if (rs->last_rt.ncolor != 1u || !rs->last_rt.depth.tex || !rs->have_ds || !rs->ds.depthTestEnable || rs->ds.depthWriteEnable) {
        return false;
    }
    const NvnTexHost *const t = nvn_tex_host(rs->last_rt.color[0].tex);
    return t && t->format == 0x2Au && t->width >= 640u;
}

/* How much of somebody there is while they fade before the camera, as notes/fade/fade_even.glsl has it: by their fade word (gpu_early_z's table says where it lies). Less than 0: it cannot be read. */
static float pe_share(const NvnReplayState *rs)
{
    const NvnShader *const f = stage_shader(rs, DkStage_Fragment);
    const NvnEarlyZ *const z = f ? f->ez : NULL;
    uint32_t w;
    float fade;
    if (!z || z->kind != NVN_EZ_FADE) {
        return 1.0f;
    }
    const NvnDither d = {.bank = z->bank, .offset = z->offset};
    if (!dith_read(rs, &d, &w)) {
        return -1.0f;
    }
    memcpy(&fade, &w, sizeof(fade));
    if (!(fade < 0.833299994f)) {
        return 1.0f;
    }
    fade = 1.0f - 1.25f * (0.833299994f - fade);
    return fade > 0.02f ? fade : -1.0f; /* a fiftieth: people_over.glsl takes less for nobody */
}

static bool g_pe_is_big; /* (sf410) the last one pe_whose was asked of is too big for somebody */

/* (sf411) The game writes a thing's numbers in its lists when it moves: until the GPU has come by there the memory cannot be read, and in one frame of sixty all heads of hair and the hero's bag stayed out of the list of people for it, stood as the frame had them, and jumped.
 * So what the lists write is kept as it goes by. Where nothing is kept, the memory says what stood there a frame ago: the way of the frame before. */
#define PE_KEPT 512u
static struct {
    uint64_t at;
    float m[4 * 14];
} g_pe_kept[PE_KEPT];
volatile uint32_t g_o2n_pe_room[6]; /* left out: beyond the reach (or too many draws), too many things, vertices, numbers that cannot be had; and had from what was kept, from the frame before */
static __attribute__((noinline)) void pe_written(uint64_t at, uint32_t off, uint32_t size, const void *data)
{
    if (g_pe_go && !off && size >= sizeof(g_pe_kept[0].m) && !(at & 0xFFu)) {
        const uint32_t i = (uint32_t)(at >> 8) & (PE_KEPT - 1u);
        g_pe_kept[i].at = at;
        memcpy(g_pe_kept[i].m, data, sizeof(g_pe_kept[0].m));
    }
}

/* (sf412) Not everybody has room in a crowd, and until now whoever the game drew last had none: all heads of hair and the hero's bag, in some frames and not in others. So the nearest come first: how far away the first one is that would not fit, by the last frame's things and their vertices.
 * (The parts of somebody stand in the same place: he is in with all of them or with none.) */
#define PE_SEEN 128u
static struct {
    uint64_t vb, prim;
    float far_; /* from the camera, centimetres, squared */
    uint32_t verts;
} g_pe_seen[PE_SEEN];
static uint32_t g_pe_seen_n;
static float g_pe_reach = 3e38f;
volatile uint32_t g_o2n_pe_near = 1u; /* a test's switch: 0: in the game's order */
volatile uint32_t g_o2n_pe_most; /* (sf421) vertices of a frame at most, 0: as many as there is room for: whoever is left out stays as the frame has him, and goes with the camera as the walls do */
volatile uint32_t g_o2n_pe_want[4];   /* the last frame: things, their vertices (k), how far the reach goes (centimetres; 0: everybody); the most vertices of any frame (k) */

/* A new frame: the reach by the one before. */
static void pe_reach(void)
{
    uint32_t all = 0, v = 0, i = 0;
    for (uint32_t a = 0; a < g_pe_seen_n; a++) { /* nearest first */
        const __typeof__(g_pe_seen[0]) x = g_pe_seen[a];
        uint32_t b = a;
        for (; b && g_pe_seen[b - 1u].far_ > x.far_; b--) {
            g_pe_seen[b] = g_pe_seen[b - 1u];
        }
        g_pe_seen[b] = x;
        all += x.verts;
    }
    const uint32_t room = PE_VERTS - PE_VERTS / 32u, most = g_o2n_pe_most && g_o2n_pe_most < room ? g_o2n_pe_most : room;
    while (i < g_pe_seen_n && i < PE_SETS - 4u && (!i || v + g_pe_seen[i].verts <= most)) {
        v += g_pe_seen[i++].verts;
    }
    const float reach = i < g_pe_seen_n && g_o2n_pe_near ? g_pe_seen[i].far_ : 3e38f;
    if (!(reach > g_pe_reach && reach < g_pe_reach * 1.44f)) { /* (whoever stands on the border is not let in and out by turns: a fifth farther before it grows) */
        g_pe_reach = reach;
    }
    g_o2n_pe_want[0] = g_pe_seen_n;
    g_o2n_pe_want[1] = all >> 10;
    g_o2n_pe_want[2] = g_pe_reach < 1e12f ? (uint32_t)__builtin_sqrtf(g_pe_reach) : 0u;
    g_o2n_pe_want[3] = all >> 10 > g_o2n_pe_want[3] ? all >> 10 : g_o2n_pe_want[3];
    g_pe_seen_n = 0;
}

/* Whose draw this is: the same mesh of the same thing through the same shader, as much of it. */
static PeSet *pe_whose(const NvnReplayState *rs, uint64_t vb, uint32_t verts, uint64_t vs, float share, uint64_t ib)
{
    const PeSet *kin = NULL;
    const uint64_t *const mb = rs->ubo[NVN_STAGE_VERTEX][2];
    for (uint32_t i = g_pe.sets; i-- > 0u;) {
        PeSet *const s = &g_pe.set[i];
        if (s->vb == vb && s->prim == mb[0]) {
            if (s->vs == vs && s->share == share) {
                return s;
            }
            kin = s;
        }
    }
    /* The parts of a mesh have vertices of their own in one buffer: another material's shader leaves its own in the same place. (Not where it draws the same triangles over again, an outline swollen by its shader: those are the same vertices somewhere else.) */
    for (uint32_t i = 0; kin && i < g_pe.n; i++) {
        const PeSet *const s = &g_pe.set[g_pe.d[i].set];
        kin = s->vb == vb && s->prim == mb[0] && g_pe.d[i].ib == ib ? NULL : kin;
    }
    float m[4 * 14];
    const bool room = g_pe.sets < PE_SETS && (kin || verts <= PE_VERTS - g_pe.verts);
    const uint8_t *p = skin_cpu(mb[0], sizeof(m));
    bool stale = false;
    if (!p) { /* (sf411) */
        const uint32_t i = (uint32_t)(mb[0] >> 8) & (PE_KEPT - 1u);
        p = g_pe_kept[i].at == mb[0] ? (const uint8_t *)g_pe_kept[i].m : NULL;
        g_o2n_pe_room[4] += p != NULL;
        if (!p) {
            p = fold_cpu(mb[0], sizeof(m));
            stale = p != NULL;
            g_o2n_pe_room[5] += stale;
        }
    }
    if (!p) {
        g_o2n_pe_n[PEN_ROOM]++;
        g_o2n_pe_room[3]++;
        return NULL;
    }
    memcpy(m, p, sizeof(m)); /* LocalToWorld in rows 0 to 3, the middle of the thing and its radius in row 5, the last frame's LocalToWorld in 10 to 13 */
    const uint32_t big = g_o2n_pe_big, size = m[23] > 0.0f && m[23] < 1e8f ? (uint32_t)m[23] : 0u;
    if (big && size > big) {
        g_o2n_pe_n[PEN_BIG]++;
        g_pe_is_big = !stale; /* (of a frame ago: it may be the size of another thing, and somebody would be learnt as a wall) */
        g_o2n_pe_r[PE_SETS - 1u] = size;
        return NULL;
    }
    /* (sf412) */
    const float dx = m[12] - g_cam_eye[0], dy = m[13] - g_cam_eye[1], dz = m[14] - g_cam_eye[2], far2 = dx * dx + dy * dy + dz * dz;
    uint32_t at = 0;
    while (at < g_pe_seen_n && (g_pe_seen[at].vb != vb || g_pe_seen[at].prim != mb[0])) {
        at++;
    }
    if (at == g_pe_seen_n && at < PE_SEEN) {
        g_pe_seen[at].vb = vb;
        g_pe_seen[at].prim = mb[0];
        g_pe_seen[at].far_ = far2 >= 0.0f && far2 < 1e30f ? far2 : 1e30f;
        g_pe_seen[at].verts = kin ? 0u : verts;
        g_pe_seen_n++;
    }
    if (!room || !(far2 < g_pe_reach)) {
        g_o2n_pe_n[PEN_ROOM]++;
        g_o2n_pe_room[!(far2 < g_pe_reach) ? 0 : g_pe.sets < PE_SETS ? 2 : 1]++;
        return NULL;
    }
    g_o2n_pe_r[g_pe.sets] = size;
    PeSet *const s = &g_pe.set[g_pe.sets++];
    float far_ = 0.0f;
    for (uint32_t k = 0; k < 3u; k++) {
        s->pos[k] = m[12u + k];
        s->way[k] = m[12u + k] - m[52u + k];
        far_ += s->way[k] * s->way[k];
    }
    s->put = !(far_ < PE_FAR * PE_FAR);
    s->on = s->was = 0xFFu; /* (sf469) */
    s->turns = pe_axes(m, s->r1) && pe_axes(m + 40, s->r0) && pe_sound(s->r0, s->r1) && !s->put && !stale;
    if (stale && s->put) { /* the memory of another thing: nothing is known of its way */
        s->put = false;
        s->way[0] = s->way[1] = s->way[2] = 0.0f;
    }
    g_o2n_pe_n[PEN_PUT] += s->put;
    s->bent[0] = s->bent[1] = s->bent[2] = 0.0f; /* (sf460) the same thing in the last frame's list: that mesh, where this one came from */
    uint32_t before = 0;
    for (; before < g_pe_was_n; before++) {
        const float x = g_pe_was[before].pos[0] - m[52], y = g_pe_was[before].pos[1] - m[53], z = g_pe_was[before].pos[2] - m[54];
        if (g_pe_was[before].vb == vb && !g_pe_was[before].put && x * x + y * y + z * z < 1.0f) {
            break;
        }
    }
    if (before < g_pe_was_n && !s->put && !stale && g_pe.step && g_pe.step_was) {
        const float *const w = g_pe_was[before].way;
        const double was[3] = {w[0], w[1], w[2]}, is[3] = {s->way[0], s->way[1], s->way[2]};
        double e[3];
        way_bend(was, g_pe.step_was, is, g_pe.step, e);
        for (uint32_t k = 0; k < 3u; k++) {
            s->bent[k] = (float)e[k];
        }
        g_o2n_ah_bent[0]++;
        s->was = (uint8_t)before; /* (sf469) */
    } else {
        g_o2n_ah_bent[1]++;
    }
    s->vb = vb;
    s->prim = mb[0];
    s->vs = vs;
    s->share = share;
    s->paler = share < 1.0f;
    for (uint32_t i = 0; i < g_pe_was_n && !s->paler; i++) {
        s->paler = g_pe_was[i].vb == vb && g_pe_was[i].share < 1.0f;
    }
    s->at = kin ? kin->at : g_pe.verts;
    s->verts = verts;
    g_pe.verts += kin ? 0u : verts;
    g_o2n_pe_n[PEN_KIN] += kin != NULL;
    const NvnShader *const f = stage_shader(rs, DkStage_Fragment);
    s->cut = f && (f->nc2tex || f->ntex);
    return s;
}

volatile uint32_t g_o2n_pe_late[2]; /* (sf450) draws whose form was still being read; forms this session read */
/* (sf432) The form of a vertex shader that keeps its vertices, NULL: the pack has none (particles: they stay as the picture has them), or it is still being read. Looked for first: load_shader calls a shader it does not find an error. */
static NvnShader *pe_form(uint64_t key, uint64_t kind)
{
    static uint64_t none[128];
    static uint32_t n;
    PackPart *part = NULL;
    key = kind | (key & 0xFFFFFFFFFFFFull);
    if (vsp_known(key)) {
        return vsp_shader(key);
    }
    for (uint32_t i = 0; i < 128u; i++) {
        if (none[i] == key) {
            return NULL;
        }
    }
    if (!pack_find(key, &part)) {
        none[n++ % 128u] = key;
        return NULL;
    }
    if (!pf_beside(key)) {
        g_o2n_pe_late[0]++;
        return NULL;
    }
    g_o2n_pe_late[1]++;
    return vsp_shader(key);
}

/* (sf485) At a list's first draw: does the camera go on from the last frame, and the list's number for the shaders. */
static void pe_goes_on(NvnQueueHost *q, const NvnReplayState *rs)
{
    const uint8_t *p = NULL;
    uint64_t most = 0;
    for (uint32_t i = 0; i < 4u; i++) { /* the view's numbers: 5776 bytes, more than a vertex shader has of anything else but instances */
        const uint64_t *const u = rs->ubo[NVN_STAGE_VERTEX][i];
        if (u[0] && u[1] >= 114u * 16u && u[1] < 8192u && u[1] > most) {
            most = u[1];
            p = skin_cpu(u[0], 114u * 16u);
        }
    }
    g_pe_goes_on = false;
    if (p) {
        uint32_t was[19];
        memcpy(was, p + 91u * 16u, 64);
        memcpy(was + 16, p + 113u * 16u, 12);
        g_pe_goes_on = g_pe_vp.frame + 1u == g_pe.frame && !memcmp(was, g_pe_vp.m, sizeof(was));
        memcpy(g_pe_vp.m, p, 64);
        memcpy(g_pe_vp.m + 16, p + 70u * 16u, 12);
        g_pe_vp.frame = g_pe.frame;
    }
    g_o2n_pe_once_n[4]++;
    g_o2n_pe_once_n[5] += g_pe_goes_on;
    g_pe_no++;
    if (g_pe_stamps) {
        g_pe_stamps[(g_pe_no & 7u) * 64u] = g_pe_no & 255u;
        g_pe_stamps[(g_pe_no & 7u) * 64u + 1u] = (g_pe_no - 1u) & 255u;
        dkCmdBufBarrier(q->cb, DkBarrier_None, DkInvalidateFlags_Shader); /* what a shader read of that half of the memory two frames ago */
    }
}

/* The number in the last list of the thing whose very triangles these are; PE_SETS: they were not in it. */
static uint32_t pe_draw_was(const PeSet *s, uint64_t ib, uint32_t count, int32_t base)
{
    for (uint32_t j = 0; j < g_pe_dwas_n; j++) { /* (a frame draws in the last one's order, mostly) */
        const uint32_t i = (g_pe_dwas_at + j) % g_pe_dwas_n, k = g_pe_dwas[i].set;
        if (g_pe_dwas[i].ib != ib || g_pe_dwas[i].count != count || g_pe_dwas[i].base != base || g_pe_was[k].vb != s->vb || g_pe_was[k].vs != s->vs || g_pe_was[k].verts != s->verts || g_pe_was[k].put) {
            continue;
        }
        const float x = g_pe_was[k].pos[0] - (s->pos[0] - s->way[0]), y = g_pe_was[k].pos[1] - (s->pos[1] - s->way[1]), z = g_pe_was[k].pos[2] - (s->pos[2] - s->way[2]);
        if (x * x + y * y + z * z < 1.0f) {
            g_pe_dwas_at = i + 1u;
            return k;
        }
    }
    return PE_SETS;
}

/* A draw into the velocity buffer that is about to go out (everything is bound, its condition set): through the shader that leaves its vertices, and into the list. */
static __attribute__((noinline)) void pe_take(NvnQueueHost *q, const RecDrawIdx *r, bool lod, uint32_t csk)
{
    NvnReplayState *const rs = &q->rs;
    if (g_pe.frame != g_presents_seen + 1u) {
        g_pe_was_n = g_pe.frame == g_presents_seen ? g_pe.sets : 0u;
        for (uint32_t i = 0; i < g_pe_was_n; i++) {
            g_pe_was[i].vb = g_pe.set[i].vb;
            g_pe_was[i].share = g_pe.set[i].share;
            memcpy(g_pe_was[i].pos, g_pe.set[i].pos, sizeof(g_pe_was[0].pos));
            memcpy(g_pe_was[i].way, g_pe.set[i].way, sizeof(g_pe_was[0].way));
            g_pe_was[i].put = g_pe.set[i].put;
            g_pe_was[i].turns = g_pe.set[i].turns; /* (sf469) */
            g_pe_was[i].at = g_pe.set[i].at;
            g_pe_was[i].verts = g_pe.set[i].verts;
            g_pe_was[i].vs = g_pe.set[i].vs; /* (sf485) */
            memcpy(g_pe_was[i].r0, g_pe.set[i].r0, sizeof(g_pe_was[0].r0));
        }
        g_pe_dwas_n = g_pe_was_n ? g_pe.n : 0u; /* (sf485) */
        g_pe_dwas_at = 0;
        for (uint32_t i = 0; i < g_pe_dwas_n; i++) {
            g_pe_dwas[i].ib = g_pe.d[i].ib;
            g_pe_dwas[i].count = g_pe.d[i].count;
            g_pe_dwas[i].set = g_pe.d[i].set;
            g_pe_dwas[i].base = g_pe.d[i].base;
        }
        g_pe.step_was = g_pe_was_n ? g_pe.step : 0u;
        g_pe.step = o2n_pace_frame();
        g_pe.frame = g_presents_seen + 1u;
        pe_reach();
        g_pe.n = g_pe.sets = g_pe.verts = g_pe.idx = 0;
        g_pe.half ^= 1u;
        pe_goes_on(q, rs); /* (sf485) */
    }
    const NvnShader *const v = stage_shader(rs, DkStage_Vertex), *p = NULL;
    const uint32_t a = rs->va_n ? rs->va_words[0] : 1u << 6, sb = VA_BUF(a), parts = lod ? g_lod_n : 1u;
    const uint64_t *const mb = rs->ubo[NVN_STAGE_VERTEX][2];
    const float share = pe_share(rs);
    PeSet *s = NULL;
    g_pe_is_big = false;
    bool plain = v && !rs->gover[DkStage_Vertex] && r->prim == DkPrimitive_Triangles && r->type != DkIdxFormat_Uint8 && r->instances <= 1u && !rs->gprog[DkStage_Geometry] && !rs->gprog[DkStage_TessCtrl] && !rs->gprog[DkStage_TessEval] && !rs->fold_n && !rs->pf_fvs &&
                 !rs->cond_mode && !rs->unshown && !VA_FIXED(a) && !VA_OFF(a) && sb < 16u && sb < rs->vs_n && rs->vs_words[sb * 2u] == 12u && !rs->vs_words[sb * 2u + 1u] && rs->vb_addr[sb] && mb[0] && mb[1] >= 14u * 16u;
    for (uint32_t i = 0; lod && i < parts; i++) {
        plain = plain && g_lod_sub[i].insts <= 1u;
    }
    if (!plain || g_pe.n + parts > PE_DRAWS) {
        g_o2n_pe_n[plain ? PEN_ROOM : PEN_SHAPE]++;
        g_o2n_pe_room[0] += plain;
        if (!plain) {
            const bool why[16] = {!v, rs->gover[DkStage_Vertex] != 0, r->prim != DkPrimitive_Triangles, r->type == DkIdxFormat_Uint8, r->instances > 1u, rs->gprog[DkStage_Geometry] || rs->gprog[DkStage_TessCtrl] || rs->gprog[DkStage_TessEval], rs->fold_n != 0, rs->pf_fvs != 0,
                                  rs->cond_mode != 0, rs->unshown != 0, VA_FIXED(a) || VA_OFF(a), sb >= 16u || sb >= rs->vs_n, sb < 16u && (rs->vs_words[sb * 2u] != 12u || rs->vs_words[sb * 2u + 1u]), sb < 16u && !rs->vb_addr[sb], !mb[0] || mb[1] < 14u * 16u, lod};
            for (uint32_t i = 0; i < 16u; i++) {
                g_o2n_pe_why[i] += why[i];
            }
            g_o2n_pe_key[0] = v ? (uint32_t)(v->key >> 32) : 0u;
            g_o2n_pe_key[1] = v ? (uint32_t)v->key : 0u;
        }
    } else if (share < 0.0f) {
        g_o2n_pe_n[PEN_UNREAD]++;
    } else if (share < (float)(__atomic_load_n(&g_o2n_cam_still, __ATOMIC_RELAXED) && g_o2n_pe_faint_s > g_o2n_pe_faint ? g_o2n_pe_faint_s : g_o2n_pe_faint) * 0.01f) { /* (sf481) next to nothing is left of him: as the frame has him */
        g_o2n_pe_fainted++;
    } else if (!(p = pe_form(v->key, PE_VS)) || !vsp_fits(v, p, true, stage_shader(rs, DkStage_Fragment))) {
        g_o2n_pe_n[PEN_SHADER]++;
        g_o2n_pe_key[0] = (uint32_t)(v->key >> 32);
        g_o2n_pe_key[1] = (uint32_t)v->key;
    } else {
        s = pe_whose(rs, rs->vb_addr[sb], rs->vb_size[sb] / 12u, v->key, share, lod ? g_lod_sub[0].ib : r->ib);
        g_o2n_pe_n[PEN_FADES] += s && share < 1.0f;
    }
    if (!s) { /* they stay as the frame has them: the motion alone; (sf410) a big thing the fourth number as well, by which pass 1 knows it: it belongs to the ground behind people, whatever way it goes (notes/upscaler/fast/pass1.glsl) */
        DkColorWriteState w;
        dkColorWriteStateDefaults(&w);
        w.masks = (rs->have_qc & 4u ? rs->qc_chmask : w.masks) & (DkColorMask_R | DkColorMask_G | (g_pe_is_big ? DkColorMask_A : 0u));
        dkCmdBufBindColorWriteState(q->cb, &w);
        g_pe_masked = 1;
        return;
    }
    uint32_t k = PE_SETS; /* (sf485) */
    if (g_o2n_pe_once && g_pe_stamps && !s->put) {
        if (!g_pe_goes_on) {
            g_o2n_pe_once_n[1]++;
        } else {
            for (uint32_t i = 0; i < parts && (!i || k != PE_SETS); i++) {
                const uint32_t w = pe_draw_was(s, lod ? g_lod_sub[i].ib : r->ib, lod ? g_lod_sub[i].count : r->count, lod ? 0 : r->base_vertex);
                k = !i || w == k ? w : PE_SETS;
            }
            if (k == PE_SETS) {
                g_o2n_pe_once_n[2]++;
            } else {
                const NvnShader *const o = pe_form(v->key, PE_VS_ONCE);
                if (o && vsp_fits(v, o, true, stage_shader(rs, DkStage_Fragment))) {
                    p = o;
                    g_o2n_pe_once_n[0]++;
                } else {
                    k = PE_SETS;
                    g_o2n_pe_once_n[3]++;
                }
            }
        }
    }
    const DkGpuAddr halves = dkMemBlockGetGpuAddr(g_pe.mem);
    const DkBufExtents e = {halves + (DkGpuAddr)g_pe.half * PE_HALF + (DkGpuAddr)s->at * 24u, s->verts * 24u};
    if (!rs->vsp_on || rs->vsp_cur != p) {
        const DkShader *const sh = &p->shader;
        dkCmdBufBindShaders(q->cb, DkStageFlag_Vertex, &sh, 1);
        rs->vsp_on = 1;
        rs->vsp_cur = p;
    }
    if (g_pe_stamps) { /* 13: the lists' numbers; 14: the last list; 15: this one */
        const DkBufExtents all[3] = {{dkMemBlockGetGpuAddr(g_pe_stamp) + (g_pe_no & 7u) * 256u, 16u}, k != PE_SETS ? (DkBufExtents){halves + (DkGpuAddr)(g_pe.half ^ 1u) * PE_HALF + (DkGpuAddr)g_pe_was[k].at * 24u, s->verts * 24u} : e, e};
        dkCmdBufBindStorageBuffers(q->cb, DkStage_Vertex, 13, all, 3);
    } else {
        dkCmdBufBindStorageBuffers(q->cb, DkStage_Vertex, 15, &e, 1);
    }
    for (uint32_t i = 0; i < parts; i++) {
        PeDraw *const d = &g_pe.d[g_pe.n++];
        d->ib = lod ? g_lod_sub[i].ib : r->ib;
        d->count = lod ? g_lod_sub[i].count : r->count;
        d->wide = lod ? g_lod_sub[i].wide != 0 : r->type == DkIdxFormat_Uint32;
        d->base = lod ? 0 : r->base_vertex;
        d->cond = csk & 0x40000000u ? g_ck_vel_at : 0u;
        d->set = (uint8_t)(s - g_pe.set);
        d->rast = rs->rast;
        d->rast.rasterizerEnable = 1;
        d->rast.depthClampEnable = rs->depth_clamp;
        d->rast.depthBiasEnableMask = 0;
        if (rs->provoking) {
            d->rast.provokingVertex = rs->provoking == 1 ? DkProvokingVertex_First : DkProvokingVertex_Last;
        }
        g_pe.idx += d->count;
    }
}

/* Behind such a draw. */
static inline __attribute__((always_inline)) void pe_after(NvnQueueHost *q)
{
    if (__builtin_expect(g_pe_masked, 0)) {
        g_pe_masked = 0;
        color_mask_bind(q);
    }
}

/* nvn_taau.c, people_vsh.glsl bound and its first block: all of the frame's list, whatever queue cb is for. cpu, gpu: PE_SETS blocks of 256 bytes. body: how much of its last way the whole of somebody goes on by itself; view, clip: the newest camera's turn and projection. */
static const float (*g_pe_view)[4], (*g_pe_clip)[4];
static const float *g_pe_eye; /* (sf469) */
/* (sf372) Whoever fades before the camera lets through who stands behind him: both are there, so they go out in two layers. Bits: 1 somebody is all there, 2 somebody fades. */
#define PE_WHOLE 0.995f
uint32_t o2n_people_layers(void)
{
    uint32_t m = 0;
    for (uint32_t i = 0; i < g_pe.n; i++) {
        m |= g_pe.set[g_pe.d[i].set].share >= PE_WHOLE ? 1u : 2u;
    }
    return m;
}

/* (sf487) Is somebody in the list of whom less than half is there? */
bool o2n_people_pale(void)
{
    for (uint32_t i = 0; i < g_pe.n; i++) {
        if (g_pe.set[g_pe.d[i].set].share < 0.5f) {
            return true;
        }
    }
    return false;
}

volatile uint32_t g_o2n_pe_front = 1u; /* a test's switch: 0: in the game's own order */
/* (sf469) The jitter in the numbers of the list that is there and of the one before it. */
static struct {
    uint64_t frame;
    float jit[4];
} g_pe_jit[2];
static void pe_jitter(const float jit[4])
{
    if (g_pe_jit[0].frame != g_pe.frame) {
        g_pe_jit[1] = g_pe_jit[0];
    }
    g_pe_jit[0].frame = g_pe.frame;
    memcpy(g_pe_jit[0].jit, jit, sizeof(g_pe_jit[0].jit));
}

bool o2n_people_ere(float jit[4], float step[2], const float **clip)
{
    *clip = &g_pe_clip[0][0];
    if (!(g_o2n_ah_bend & 8u) || g_pe_jit[1].frame + 1u != g_pe.frame || !g_pe_was_n || !g_pe.step || !g_pe.step_was) {
        return false;
    }
    memcpy(jit, g_pe_jit[1].jit, sizeof(g_pe_jit[1].jit));
    step[0] = (float)g_pe.step / (float)g_pe.step_was;
    step[1] = (float)g_pe.step / (float)(g_pe.step + g_pe.step_was);
    return true;
}

/* What takes a point from where it stood (its thing's axes and middle then; NULL: they are as they will be) to where it is in the picture that is made: for x, y, w of the newest clip space, three columns and what is added. */
static void pe_map(const double clip[9], const double back[9], const float *axes, const double from[3], const double turn[9], const double at[3], volatile float *u)
{
    double q[9], t[9], k[9], d[3];
    for (uint32_t i = 0; i < 9u; i++) {
        k[i] = i % 4u ? 0.0 : 1.0;
    }
    if (axes) {
        for (uint32_t i = 0; i < 9u; i++) {
            const float *const r = axes + i / 3u;
            const double *const c = turn + i % 3u;
            q[i] = r[0] * c[0] + r[3] * c[3] + r[6] * c[6];
        }
        m3_mul(back, q, t);
        m3_mul(t, clip, k);
    }
    for (uint32_t j = 0; j < 3u; j++) {
        const double f[3] = {from[0] - g_pe_eye[0], from[1] - g_pe_eye[1], from[2] - g_pe_eye[2]};
        d[j] = at[j] - g_pe_eye[j] - (axes ? f[0] * q[j] + f[1] * q[3u + j] + f[2] * q[6u + j] : f[j]);
    }
    for (uint32_t i = 0; i < 3u; i++) {
        for (uint32_t j = 0; j < 3u; j++) {
            u[4u * i + j] = (float)k[3u * i + j];
        }
        u[4u * i + 3u] = 0.0f;
        u[12u + i] = (float)(d[0] * clip[i] + d[1] * clip[3u + i] + d[2] * clip[6u + i]);
    }
    u[15] = 0.0f;
}

/* Everybody's block of people_arc_vsh.glsl. */
static void pe_sent(volatile uint8_t *cpu)
{
    double w[9], b[9];
    for (uint32_t i = 0; i < 9u; i++) { /* a way in the world to x, y, w of clip space, and back */
        const float *const v = g_pe_view[i / 3u];
        const uint32_t c = i % 3u == 2u ? 3u : i % 3u;
        w[i] = (double)v[0] * g_pe_clip[0][c] + (double)v[1] * g_pe_clip[1][c] + (double)v[2] * g_pe_clip[2][c];
    }
    for (uint32_t i = 0; i < 9u; i++) {
        const uint32_t r = i % 3u, c = i / 3u, r1 = (r + 1u) % 3u, r2 = (r + 2u) % 3u, c1 = (c + 1u) % 3u, c2 = (c + 2u) % 3u;
        b[i] = w[3u * r1 + c1] * w[3u * r2 + c2] - w[3u * r1 + c2] * w[3u * r2 + c1];
    }
    const double det = w[0] * b[0] + w[1] * b[3] + w[2] * b[6];
    const bool sound = det > 1e-9 || det < -1e-9;
    for (uint32_t i = 0; i < 9u && sound; i++) {
        b[i] /= det;
    }
    pe_roots();
    for (uint32_t i = 0; i < g_pe.sets; i++) {
        const PeSet *const s = &g_pe.set[i];
        volatile float *const u = (volatile float *)(cpu + i * 256u);
        const bool known = (g_o2n_ah_bend & 8u) && pe_known(s) && !s->put;
        double turn[9], at[3], then_[3], ere[3];
        const bool arc = pe_place(s, g_pe_own, g_pe_body, turn, at) && sound, ere_ok = known && (!arc || g_pe_was[s->was].turns);
        const double is[3] = {s->pos[0], s->pos[1], s->pos[2]};
        for (uint32_t k = 0; k < 3u; k++) {
            then_[k] = s->put ? is[k] : (double)s->pos[k] - s->way[k];
            ere[k] = ere_ok ? (double)g_pe_was[s->was].pos[k] - g_pe_was[s->was].way[k] : is[k];
        }
        u[0] = s->put ? 0.0f : 1.0f;
        u[1] = s->share;
        u[2] = s->cut ? 1.0f : 0.0f;
        u[3] = s->paler ? 1.0f : 0.0f;
        pe_map(w, b, arc ? s->r1 : NULL, is, turn, at, u + 4);
        pe_map(w, b, arc ? s->r0 : NULL, then_, turn, at, u + 20);
        pe_map(w, b, arc && ere_ok ? g_pe_was[s->was].r0 : NULL, ere, turn, at, u + 36);
        u[52] = ere_ok ? 1.0f : 0.0f;
        u[53] = g_o2n_pe_show;
        u[54] = u[55] = 0.0f;
    }
}

void o2n_people_send(DkCmdBuf cb, volatile uint8_t *cpu, DkGpuAddr gpu, float body, uint32_t layers)
{
    const DkGpuAddr mem = dkMemBlockGetGpuAddr(g_pe.mem) + (DkGpuAddr)g_pe.half * PE_HALF;
    pe_sent(cpu);
    /* (sf389) Whoever is nearer first: what he hides of the others falls to the depth test before any pixel of theirs is asked (in a battle two thirds of what this pass cost). By how far off they stand along the camera's way of looking; a thing's own draws keep their order. */
    uint8_t row[PE_SETS], next[PE_DRAWS], first[PE_SETS], last[PE_SETS];
    float off[PE_SETS];
    const bool front = g_o2n_pe_front != 0;
    for (uint32_t i = 0; i < g_pe.sets; i++) {
        const float *const q = g_pe.set[i].pos;
        const float d = front ? q[0] * g_pe_view[0][2] + q[1] * g_pe_view[1][2] + q[2] * g_pe_view[2][2] : 0.0f;
        uint32_t k = i;
        for (; k && off[k - 1u] > d; k--) {
            off[k] = off[k - 1u];
            row[k] = row[k - 1u];
        }
        off[k] = d;
        row[k] = (uint8_t)i;
        first[i] = last[i] = 0xFFu;
    }
    for (uint32_t i = 0; i < g_pe.n; i++) {
        const uint32_t k = g_pe.d[i].set;
        if (first[k] == 0xFFu) {
            first[k] = (uint8_t)i;
        } else {
            next[last[k]] = (uint8_t)i;
        }
        last[k] = (uint8_t)i;
        next[i] = 0xFFu;
    }
    uint64_t cond = 0;
    uint32_t set = ~0u, rast = ~0u, sent = 0;
    const PeDraw *was = NULL;
    static const DkVtxAttribState at[4] = {{.bufferId = 0, .offset = 0, .size = DkVtxAttribSize_3x32, .type = DkVtxAttribType_Float}, {.bufferId = 0, .offset = 12, .size = DkVtxAttribSize_3x32, .type = DkVtxAttribType_Float},
                                           {.bufferId = 1, .offset = 0, .size = DkVtxAttribSize_3x32, .type = DkVtxAttribType_Float}, {.bufferId = 1, .offset = 12, .size = DkVtxAttribSize_3x32, .type = DkVtxAttribType_Float}};
    static const DkVtxBufferState of[2] = {{24, 0}, {24, 0}};
    const DkGpuAddr old = dkMemBlockGetGpuAddr(g_pe.mem) + (DkGpuAddr)(g_pe.half ^ 1u) * PE_HALF; /* (sf469) the last frame's list */
    dkCmdBufBindVtxAttribState(cb, at, 4); /* (sf372) */
    dkCmdBufBindVtxBufferState(cb, of, 2);
    for (uint32_t j = 0; j < g_pe.sets; j++) {
      if (!(layers & (g_pe.set[row[j]].share >= PE_WHOLE ? 1u : 2u))) {
          continue;
      }
      for (uint32_t i = first[row[j]]; i != 0xFFu; i = next[i]) {
        const PeDraw *const d = &g_pe.d[i];
        if (d->set != set) {
            const PeSet *const s = &g_pe.set[set = d->set];
            const DkBufExtents own = {mem + (DkGpuAddr)s->at * 24u, s->verts * 24u};
            const DkBufExtents e[2] = {own, pe_known(s) ? (DkBufExtents){old + (DkGpuAddr)g_pe_was[s->was].at * 24u, s->verts * 24u} : own};
            dkCmdBufBindVtxBuffers(cb, 0, e, 2);
            dkCmdBufBindUniformBuffer(cb, DkStage_Vertex, 1, gpu + set * 256u, 256u);
        }
        if (d->cond != cond) {
            cond = d->cond;
            o2nCmdBufSetRenderCondition(cb, cond, cond ? 4 : 1);
        }
        uint32_t w;
        memcpy(&w, &d->rast, sizeof(w));
        if (w != rast) {
            rast = w;
            dkCmdBufBindRasterizerState(cb, &d->rast);
        }
        if (!was || d->ib != was->ib || d->wide != was->wide) {
            dkCmdBufBindIdxBuffer(cb, d->wide ? DkIdxFormat_Uint32 : DkIdxFormat_Uint16, d->ib);
        }
        dkCmdBufDrawIndexed(cb, DkPrimitive_Triangles, d->count, 1, 0, d->base, 0);
        was = d;
        sent++;
      }
    }
    if (cond) {
        o2nCmdBufSetRenderCondition(cb, 0, 1);
    }
    dkCmdBufBindVtxAttribState(cb, NULL, 0);
    dkCmdBufBindVtxBufferState(cb, NULL, 0);
    g_o2n_pe_n[PEN_SENT] += sent;
}
