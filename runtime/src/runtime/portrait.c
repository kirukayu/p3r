#include "portrait.h"
#include <math.h>
#include <stddef.h>
#include <string.h>

uint8_t pt_kind(uint64_t ps)
{
    switch (ps) {
    case 0x583734FC9A5868ABull:
        return PT_SHADOW;
    case 0x5E7D130E7F8BD852ull:
        return PT_FACE;
    case 0xADB604E3C6809088ull:
        return PT_HOLO;
    case 0x40950B3C4CF4BD00ull:
        return PT_LETTERS;
    case 0xE6650ED760B1420Cull:
        return PT_PANEL;
    default:
        return PT_NONE;
    }
}

uint32_t pt_rows(uint32_t kind)
{
    static const uint8_t k_rows[PT_KINDS] = {0, 17, 23, 23, 27, 28};
    return kind < PT_KINDS ? k_rows[kind] : 0u;
}

static bool number(float x)
{
    return fabsf(x) < 1e6f; /* false for no number, too */
}

/* To the 256th of a pixel, as the rasterizer has its corners. */
static float snap(float x)
{
    return floorf(x * 256.0f + 0.5f) * (1.0f / 256.0f);
}

bool pt_box(const PtDraw *d, const float vp[4], float up, float box[4])
{
    static const uint16_t k_ix[6] = {0, 1, 2, 2, 1, 3}, k_uv[4][2] = {{0x3C00, 0}, {0, 0}, {0x3C00, 0x3C00}, {0, 0x3C00}};
    const float(*p)[3] = d->at, *const ax = d->obj[0], *const ay = d->obj[1], *const o = d->obj[3];
    const float(*c)[4] = d->clip;
    if (memcmp(d->ix, k_ix, sizeof(k_ix)) || memcmp(d->uv, k_uv, sizeof(k_uv)) || d->vf[1] != 1u || d->vf[3] != 0u) {
        return false;
    }
    /* right top, left top, right bottom, left bottom; flat */
    if (!(p[0][0] == p[2][0] && p[1][0] == p[3][0] && p[0][1] == p[1][1] && p[2][1] == p[3][1] && p[0][2] == 0.0f && p[1][2] == 0.0f && p[2][2] == 0.0f && p[3][2] == 0.0f)) {
        return false;
    }
    /* the object: an upright scale; the View: straight on, nothing divided, its near and far ends kept to */
    if (!(ax[0] > 0.0f && ax[1] == 0.0f && ay[0] == 0.0f && ay[1] > 0.0f && c[0][1] == 0.0f && c[0][3] == 0.0f && c[1][0] == 0.0f && c[1][3] == 0.0f && c[2][0] == 0.0f && c[2][1] == 0.0f && c[2][3] == 0.0f && c[3][3] == 1.0f)) {
        return false;
    }
    float e[2][3];
    for (uint32_t i = 0; i < 2u; i++) { /* the left top corner, the right bottom one */
        const float *const v = p[i ? 2 : 1];
        const float x = v[0] * ax[0] + (o[0] + d->move[0]), y = v[1] * ay[1] + (o[1] + d->move[1]), z = v[0] * ax[2] + v[1] * ay[2] + (o[2] + d->move[2]);
        e[i][0] = snap(vp[0] + (x * c[0][0] + c[3][0] + 1.0f) * vp[2] * 0.5f);
        e[i][1] = snap(vp[1] + (up * (y * c[1][1] + c[3][1]) + 1.0f) * vp[3] * 0.5f);
        e[i][2] = x * c[0][2] + y * c[1][2] + z * c[2][2] + c[3][2];
        if (!(e[i][2] >= 0.0f && e[i][2] <= 1.0f) || !(fabsf(e[i][0]) < 8192.0f) || !(fabsf(e[i][1]) < 8192.0f)) {
            return false;
        }
    }
    box[0] = e[0][0];
    box[1] = e[0][1];
    box[2] = e[1][0];
    box[3] = e[1][1];
    return box[2] - box[0] >= 16.0f && box[3] - box[1] >= 16.0f;
}

uint32_t pt_words(uint32_t kind, const PtDraw *d)
{
    const float(*m)[4] = d->m;
    if (kind == PT_LETTERS || kind == PT_PANEL) {
        const uint32_t a = kind == PT_LETTERS ? 5u : 4u; /* the waves are not turned */
        const bool ok = m[a][0] == 1.0f && m[a][1] == 0.0f && m[a + 1u][0] == 0.0f && m[a + 1u][1] == 1.0f && number(d->time[2]) && number(kind == PT_LETTERS ? m[26][0] : m[21][2]);
        return ok ? PT_CUT : 0u;
    }
    if (kind != PT_SHADOW && kind != PT_FACE && kind != PT_HOLO) {
        return 0;
    }
    const bool shadow = kind == PT_SHADOW;
    /* two more layers there is room for: their windows are empty */
    const bool none = shadow ? (m[11][2] <= m[9][1] || m[12][0] <= m[10][1]) && (m[14][3] <= m[12][2] || m[15][1] <= m[13][2]) : (m[16][0] <= m[13][3] || m[16][2] <= m[14][3]) && (m[19][1] <= m[17][0] || m[19][3] <= m[18][0]);
    const float opacity = shadow ? m[16][0] : m[22][3];
    if (!none || !number(opacity) || (kind == PT_HOLO && !number(d->time[2]))) {
        return 0;
    }
    uint32_t r = PT_CUT | (opacity == 1.0f ? PT_ONE : 0u);
    /* rows.tsv: no fog, the vertex stage's is 0, 0, 0, 1, the exposure 1 */
    const float(*f)[4] = d->fog; /* from row 107 */
    bool lean = opacity == 1.0f && d->pass[3] <= 0.0f && d->light[1] == 1.0f && f[0][0] == 0.0f && f[1][0] == 0.0f && f[1][2] == 0.0f && f[3][0] == 0.0f && f[3][2] == 0.0f && f[4][3] < 0.0f && d->clip[0][3] == 0.0f &&
                d->clip[1][3] == 0.0f && d->clip[2][3] == 0.0f && d->clip[3][3] == 1.0f && d->air[1] == 0.0f;
    if (!shadow) {
        lean = lean && m[3][0] >= 1.0f && m[3][1] >= 1.0f && m[3][2] >= 1.0f && m[6][1] >= 0.0f && m[20][3] == 0.0f && m[21][3] == 1.0f && m[22][0] == 1.0f;
    }
    return r | (lean ? PT_LEAN : 0u);
}

uint32_t pt_flat(uint32_t kind, uint8_t need[2][2])
{
    static const uint8_t k_need[PT_KINDS][2][2] = {[PT_SHADOW] = {{5, 1}}, [PT_FACE] = {{10, 1}, {7, 0}}, [PT_HOLO] = {{13, 1}}};
    static const uint8_t k_n[PT_KINDS] = {[PT_SHADOW] = 1, [PT_FACE] = 2, [PT_HOLO] = 1};
    if (kind >= PT_KINDS) {
        return 0;
    }
    memcpy(need, k_need[kind], sizeof(k_need[kind]));
    return k_n[kind];
}

int32_t pt_ramp(const PtDraw *d, uint32_t k)
{
    const float row = d->m[20u + k][0], at = d->m[20u + k][2];
    return row >= 0.0f && row <= 127.0f && row == floorf(row) && at == (row + 0.5f) * (1.0f / 128.0f) ? (int32_t)row : -1;
}

uint32_t pt_textures(uint32_t kind, uint8_t binding[PT_TEXTURES], uint8_t role[PT_TEXTURES])
{
    static const uint8_t k_b[PT_KINDS][PT_TEXTURES] = {[PT_SHADOW] = {1, 0, 2}, [PT_FACE] = {3, 2, 4}, [PT_HOLO] = {1, 0, 2, 4, 11}, [PT_LETTERS] = {0, 1, 2, 3, 4}, [PT_PANEL] = {2, 3, 4, 5, 7}};
    static const uint8_t k_r[PT_KINDS][PT_TEXTURES] = {[PT_SHADOW] = {PT_BASE, PT_MOUTH, PT_EYES},
                                                       [PT_FACE] = {PT_BASE, PT_MOUTH, PT_EYES},
                                                       [PT_HOLO] = {PT_BASE, PT_MOUTH, PT_EYES, PT_GLOW, PT_SHARD},
                                                       [PT_LETTERS] = {PT_WAVE, PT_WAVE, PT_WAVE, PT_WAVE, PT_SHEET},
                                                       [PT_PANEL] = {PT_WAVE, PT_WAVE, PT_WAVE, PT_WAVE, PT_WHOLE}};
    static const uint8_t k_n[PT_KINDS] = {0, 3, 3, 5, 5, 5};
    if (kind >= PT_KINDS) {
        return 0;
    }
    memcpy(binding, k_b[kind], PT_TEXTURES);
    memcpy(role, k_r[kind], PT_TEXTURES);
    return k_n[kind];
}

uint64_t pt_key(uint64_t ps, uint32_t variant)
{
    return (0xFAC0ull + variant) << 48 | (ps & 0xFFFFFFFFFFFFull);
}

uint32_t pt_variants(uint32_t kind, uint32_t lean, uint8_t v[5])
{
    static const uint8_t k_v[4][5] = {{0, 1}, {0, 1, 6, 7, 2}, {3, 4, 8, 9, 5}, {0, 1, 2, 3, 4}};
    static const uint8_t k_n[4] = {2, 5, 5, 5};
    if (lean == PT_GAME || kind < PT_SHADOW || kind > PT_HOLO) {
        return 0;
    }
    const uint32_t t = kind == PT_SHADOW ? 0u : kind == PT_HOLO ? 3u : lean == PT_GREY ? 1u : 2u;
    memcpy(v, k_v[t], 5);
    return k_n[t];
}

/* Which short shader has all a piece of class k needs (wave5/faces/cut.py). */
static uint32_t variant(uint32_t kind, uint32_t lean, uint32_t k)
{
    const uint32_t l = k & (FC_L0 | FC_L1);
    if (kind == PT_SHADOW) {
        return l ? 1u : 0u;
    }
    if (kind == PT_HOLO) {
        return k & FC_SHARD ? (k & (FC_FIG | FC_L0 | FC_L1) ? 3u : 4u) : l ? 2u : k & FC_FIG ? 1u : 0u;
    }
    if (lean == PT_RAMP) {
        return l == (FC_L0 | FC_L1) ? 5u : l == FC_L0 ? 8u : l == FC_L1 ? 9u : k & FC_EDGE ? 4u : 3u;
    }
    return l == (FC_L0 | FC_L1) ? 2u : l == FC_L0 ? 6u : l == FC_L1 ? 7u : k & FC_EDGE ? 1u : 0u;
}

/* Hundredths of a nanosecond a pixel, by class; the game's own shaders as the console's dumps have them (exp444, exp315). */
static void costs(uint32_t kind, uint32_t lean, uint16_t cost[FC_CLASSES])
{
    static const uint16_t k_game[PT_KINDS] = {0, 318, 431, 570, 174, 322}, k_shadow[2] = {80, 130}, k_holo[5] = {130, 150, 220, 290, 190}, k_grey[10] = {50, 55, 130, 90, 130, 190, 90, 90, 160, 160};
    for (uint32_t k = 0; k < FC_CLASSES; k++) {
        cost[k] = lean == PT_GAME ? k_game[kind] : kind == PT_SHADOW ? k_shadow[variant(kind, lean, k)] : kind == PT_HOLO ? k_holo[variant(kind, lean, k)] : k_grey[variant(kind, lean, k)];
    }
}
#define PIECE 40000u /* one more draw, in the same units: 0.4 us */

/* T * k less its whole part, as the shaders work it out: the product cut to a float first. */
static float part(float t, float k)
{
    volatile float a = t * k;
    return a - floorf(a);
}

static float whole_less(float x)
{
    return x - floorf(x);
}

/* The banner's waves: where the words of a wave's place and pace stand (row * 4 + column), for u and for v. */
static const uint8_t k_wave[2][4][4] = {
    {{28, 62, 29, 63}, {36, 79, 37, 80}, {44, 88, 45, 89}, {52, 97, 53, 98}},  /* 40950b3c: 7x 15z 7y 15w, 9x 19w 9y 20x, 11x 22x 11y 22y, 13x 24y 13y 24z */
    {{32, 89, 33, 90}, {24, 71, 25, 72}, {40, 98, 41, 99}, {48, 107, 49, 108}} /* e6650ed7: 8x 22y 8y 22z, 6x 17w 6y 18x, 10x 24z 10y 24w, 12x 26w 12y 27x */
};

static float ulp(float x)
{
    int e = 0;
    (void)frexpf(fabsf(x), &e);
    return ldexpf(1.0f, e - 24);
}

/* What comes along with the time: its value now (shards: added to v; waves: the offset, as a part of 1), which way it goes, and what rounding does to it on the GPU. */
static uint32_t moves(const PtAsk *a, float now[PT_MOVES], float way[PT_MOVES], float rough[PT_MOVES])
{
    const float t = a->d->time[2];
    if (a->kind == PT_HOLO) {
        static const float k_pace[3] = {0.100000001f, 0.0799999982f, 0.0599999987f};
        for (uint32_t i = 0; i < 3u; i++) {
            now[i] = part(t, k_pace[i]);
            way[i] = 1.0f;
            rough[i] = 0.0f;
        }
        return 3;
    }
    if (a->kind != PT_LETTERS && a->kind != PT_PANEL) {
        return 0;
    }
    const float *const m = &a->d->m[0][0];
    for (uint32_t i = 0; i < 4u; i++) {
        const uint8_t *const w = k_wave[a->kind == PT_PANEL][i];
        for (uint32_t k = 0; k < 2u; k++) {
            volatile float x = t * m[w[2u * k + 1u]];
            x = x + m[w[2u * k]];
            now[2u * i + k] = whole_less(x);
            way[2u * i + k] = m[w[2u * k + 1u]] < 0.0f ? -1.0f : 1.0f;
            rough[2u * i + k] = number(x) ? 3.0f * ulp(fabsf(x) + 2.0f) : 1.0f; /* 1: refused by the planner */
        }
    }
    return 8;
}

static void mix(uint64_t h[2], uint64_t v)
{
    h[0] = (h[0] ^ v) * 0x9E3779B97F4A7C15ull;
    h[0] ^= h[0] >> 32;
    h[1] = (h[1] + v) * 0xC2B2AE3D27D4EB4Full;
    h[1] ^= h[1] >> 29;
}
static void mix_floats(uint64_t h[2], const float *f, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        uint32_t w;
        memcpy(&w, f + i, 4);
        mix(h, w);
    }
}
static void mix_mask(uint64_t h[2], const PtMask *m)
{
    mix(h, (uint64_t)m->no << 32 | (m->no ? m->m.w << 14 | m->m.h << 2 : 0u) | m->edge);
}

/* A texture not known yet: one cell for all of it, with everything in it. */
static FcMask cells(const PtMask *m)
{
    static const uint8_t k_any = 0xFF;
    return m->no && m->m.cell ? m->m : (FcMask){FC_CELL, FC_CELL, &k_any};
}

/* A layer's window out of the material's rows: u, its scale, v, its scale, and the far ends (row * 4 + column). */
static const uint8_t k_win[2][2][6] = {{{11, 13, 17, 19, 21, 23}, {25, 27, 29, 31, 33, 35}},   /* 583734fc: 2w 3y 4y 4w 5y 5w; 6y 6w 7y 7w 8y 8w */
                                       {{29, 31, 35, 37, 39, 41}, {43, 45, 47, 49, 51, 53}}}; /* 5e7d130e, adb604e3: 7y 7w 8w 9y 9w 10y; 10w 11y 11w 12y 12w 13y */
static void windows(const PtAsk *a, FcQuad *q)
{
    const float *const m = &a->d->m[0][0];
    for (uint32_t i = 0; i < 2u; i++) {
        float *const w = &q->win[i].u;
        for (uint32_t k = 0; k < 6u; k++) {
            w[k] = m[k_win[a->kind != PT_SHADOW][i][k]];
        }
    }
}
_Static_assert(sizeof(FcWindow) == 6u * sizeof(float), "a window is six floats: u, su, v, sv, u1, v1");

static int32_t work_out(const PtAsk *a, const float *at, float slack, const float *rough, FcRect out[FC_RECTS])
{
    uint16_t cost[FC_CLASSES];
    costs(a->kind, a->lean, cost);
    if (a->kind == PT_LETTERS || a->kind == PT_PANEL) {
        FcTerm t[8];
        uint32_t n = 0;
        const float *const m = &a->d->m[0][0];
        const bool letters = a->kind == PT_LETTERS;
        if (letters && a->tex[4].edge == 3u && !(m[8] >= 0.0f && m[8] + m[4] <= 1.0f && m[9] >= 0.0f && m[9] + m[5] <= 1.0f)) {
            return -1; /* beyond the sheet's edge the two terms below do not hold all that such a sampler reads; inside, the filter reaches over the edge by less than it reads within, and what it meets there is one of the two or lies within */
        }
        for (uint32_t i = 0; i < 4u; i++) { /* letters: the four waves' product; the panel: their sum */
            t[n++] = (FcTerm){.m = cells(&a->tex[i]), .su = 1.0f, .ou = at[2u * i], .sv = 1.0f, .ov = at[2u * i + 1u], .loose = fmaxf(rough[2u * i], rough[2u * i + 1u]) + slack, .bits = FC_R, .group = (uint8_t)(letters ? i : 0u), .wrap = true};
        }
        const FcTerm last = {.m = cells(&a->tex[4]),
                             .su = letters ? m[4] : 1.0f, /* the sheet of letters: 1x, 2x, 1y, 2y; the panel's shape: the quad's own coordinates */
                             .ou = letters ? m[8] : 0.0f,
                             .sv = letters ? m[5] : 1.0f,
                             .ov = letters ? m[9] : 0.0f,
                             .loose = 1e-6f,
                             .bits = letters ? FC_ANY : FC_R,
                             .group = letters ? 4u : 1u};
        for (uint32_t wrap = 0; wrap < 2u; wrap++) {
            if (a->tex[4].edge >> wrap & 1u) {
                t[n] = last;
                t[n++].wrap = wrap != 0;
            }
        }
        return fc_terms(a->box, a->w, a->h, t, n, cost[1], PIECE, out);
    }
    FcQuad q, o;
    memset(&q, 0, sizeof(q));
    memcpy(&q.x0, a->box, sizeof(a->box));
    q.w = a->w;
    q.h = a->h;
    q.base = cells(&a->tex[0]);
    q.layer[0] = cells(&a->tex[1]);
    q.layer[1] = cells(&a->tex[2]);
    windows(a, &q);
    if (a->kind == PT_HOLO) {
        q.glow = cells(&a->tex[3]);
        q.shard = cells(&a->tex[4]);
        memcpy(q.shift, at, sizeof(q.shift));
        q.slack = slack;
    }
    if (a->over) {
        memset(&o, 0, sizeof(o));
        memcpy(&o.x0, a->obox, sizeof(a->obox));
        o.w = a->w;
        o.h = a->h;
        o.base = cells(&a->obase);
    }
    return fc_plan(&q, a->kind == PT_SHADOW, a->over ? &o : NULL, cost, PIECE, out);
}
_Static_assert(offsetof(FcQuad, w) == offsetof(FcQuad, x0) + 4u * sizeof(float), "a quad begins with its box");

/* The class of each piece gives its shader; those of one shader come to stand together, else as they were. */
static void by_shader(PtPlan *p, const PtAsk *a)
{
    static FcRect t[FC_RECTS];
    uint32_t n = 0;
    for (int32_t i = 0; i < p->n; i++) {
        p->r[i].cls = a->lean == PT_GAME ? PT_OWN : (uint8_t)variant(a->kind, a->lean, p->r[i].cls);
    }
    for (uint32_t v = 0; v < 10u && a->lean != PT_GAME; v++) {
        for (int32_t i = 0; i < p->n; i++) {
            if (p->r[i].cls == v) {
                t[n++] = p->r[i];
            }
        }
    }
    if (n) {
        memcpy(p->r, t, n * sizeof(t[0]));
    }
}

const PtPlan *pt_plan(PtBook *b, const PtAsk *a, float slack, bool *made)
{
    float now[PT_MOVES], way[PT_MOVES], rough[PT_MOVES];
    const uint32_t n = a->cut ? moves(a, now, way, rough) : 0u;
    slack = n && slack > 0.0f ? fminf(slack, 0.1f) : 0.0f;
    uint64_t h[2] = {(uint64_t)a->kind | (uint64_t)a->lean << 8 | (uint64_t)a->cut << 16 | (uint64_t)a->over << 24, (uint64_t)a->w << 32 | a->h};
    mix_floats(h, &slack, 1);
    if (a->cut) {
        const float *const m = &a->d->m[0][0];
        mix_floats(h, a->box, 4);
        for (uint32_t i = 0; i < PT_TEXTURES; i++) {
            mix_mask(h, &a->tex[i]);
        }
        if (a->kind == PT_LETTERS || a->kind == PT_PANEL) {
            mix_floats(h, m + 4, 2);
            mix_floats(h, m + 8, 2);
            mix_floats(h, way, n);
            mix_floats(h, rough, n); /* with a time that has grown the rounding is coarser */
        } else {
            for (uint32_t i = 0; i < 12u; i++) {
                mix_floats(h, m + k_win[a->kind != PT_SHADOW][i / 6u][i % 6u], 1);
            }
        }
        if (a->over) {
            mix_floats(h, a->obox, 4);
            mix_mask(h, &a->obase);
        }
    }
    b->turn++;
    PtPlan *old = &b->p[0];
    for (uint32_t i = 0; i < PT_PLANS; i++) {
        PtPlan *const p = &b->p[i];
        if (p->used && p->h[0] == h[0] && p->h[1] == h[1]) {
            bool good = true;
            for (uint32_t k = 0; good && k < n; k++) {
                const float off = now[k] - p->at[k];
                good = fabsf(off - floorf(off + 0.5f)) <= p->slack; /* no slack: the very same (a time that stands) */
            }
            if (good) {
                p->used = b->turn;
                *made = false;
                return p;
            }
            old = p; /* its time is over */
            break;
        }
        old = p->used < old->used ? p : old;
    }
    *made = true;
    old->h[0] = h[0];
    old->h[1] = h[1];
    old->used = b->turn;
    old->moves = (uint8_t)n;
    old->slack = slack * 0.99f; /* the rest is for rounding */
    for (uint32_t k = 0; k < n; k++) {
        old->at[k] = whole_less(now[k] + way[k] * slack * 0.98f);
    }
    if (a->cut) {
        old->n = (int16_t)work_out(a, old->at, slack, rough, old->r);
    } else {
        old->n = 1;
        old->r[0] = (FcRect){0, 0, (uint16_t)a->w, (uint16_t)a->h, FC_CLASSES - 1u};
    }
    by_shader(old, a);
    return old;
}
