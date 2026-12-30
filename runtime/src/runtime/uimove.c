/* P3R fork (sf277): what the interface draws, frame by frame (o2n/uimove.h). Service thread. */
#include "o2n/uimove.h"

#include <arm_neon.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "o2n/boot.h"
#include "o2n/diagfile.h"
#include "o2n/util.h"

/* The record: eight words ("UIM1", bytes, frames, 0 ...), then a frame's word (0xFFFFFFFF, present) before its draws; a draw: 12 words (the bytes that follow, vkey lo hi, fkey lo hi, tex, target, prim, count, stride, window, vertices kept), the matrix (16 floats), then those vertices. */
#define UIR_BYTES (12u << 20)
#define UIR_KEEP 16u /* vertices of a draw */
volatile uint32_t g_o2n_ui_go, g_o2n_ui_done;
bool g_o2n_ui_look;
static uint8_t *g_uir;
static uint32_t g_uir_at, g_uir_left, g_uir_k;
static O2nDiagFile g_uir_df;
static O2nDiagSeg g_uir_seg;

void o2n_ui_draw(const O2nUiDraw *d)
{
    const uint32_t n = d->count < UIR_KEEP ? d->count : UIR_KEEP, bytes = 64u + n * d->stride;
    if (!g_o2n_ui_look || !d->v || d->stride > 256u || g_uir_at + 48u + bytes > UIR_BYTES) {
        return;
    }
    const uint32_t h[12] = {bytes, (uint32_t)d->vkey, (uint32_t)(d->vkey >> 32), (uint32_t)d->fkey, (uint32_t)(d->fkey >> 32), d->tex, d->target, d->prim, d->count, d->stride, d->window, n};
    memcpy(g_uir + g_uir_at, h, sizeof(h));
    memset(g_uir + g_uir_at + 48u, 0, 64);
    if (d->m) {
        memcpy(g_uir + g_uir_at + 48u, d->m, 64);
    }
    memcpy(g_uir + g_uir_at + 112u, d->v, bytes - 64u);
    g_uir_at += 48u + bytes;
}

static void uir_written(O2nDiagFile *d, bool ok)
{
    (void)d;
    __atomic_store_n(&g_o2n_ui_done, ok ? g_uir_k : 0xFFFFFFFFu, __ATOMIC_RELEASE);
}

void o2n_ui_frame(uint32_t present)
{
    if (__builtin_expect(!g_o2n_ui_look, 1)) {
        const uint32_t go = __atomic_load_n(&g_o2n_ui_go, __ATOMIC_ACQUIRE);
        if (__builtin_expect(!go, 1) || o2n_diagfile_busy(&g_uir_df)) {
            return;
        }
        __atomic_store_n(&g_o2n_ui_go, 0u, __ATOMIC_RELAXED);
        if (!g_uir && !(g_uir = malloc(UIR_BYTES))) {
            uir_written(NULL, false);
            return;
        }
        g_uir_left = go < 120u ? go : 120u;
        g_uir_at = 32u;
        g_o2n_ui_look = true;
    } else if (!--g_uir_left || g_uir_at + 65536u > UIR_BYTES) {
        g_o2n_ui_look = false;
        g_uir_k++;
        const uint32_t h[8] = {0x314D4955u, g_uir_at, 0, 0, 0, 0, 0, 0};
        memcpy(g_uir, h, sizeof(h));
        O2nDiagFile *d = &g_uir_df;
        o2n_snprintf(d->path, sizeof(d->path), "%s/ui-%u.bin", o2n_log_dir(), g_uir_k);
        g_uir_seg = (O2nDiagSeg){g_uir, g_uir_at};
        d->size = g_uir_at;
        d->fill = NULL;
        d->segs = &g_uir_seg;
        d->nsegs = 1;
        d->done = uir_written;
        d->ctx = NULL;
        if (!o2n_diagfile_post(d)) {
            uir_written(NULL, false);
        }
        return;
    }
    const uint32_t f[2] = {0xFFFFFFFFu, present};
    memcpy(g_uir + g_uir_at, f, sizeof(f));
    g_uir_at += sizeof(f);
}

/* --- half way (sf279) ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- */

#define UIH_THINGS 1024u
#define UIH_VERTICES 12288u
#define UIH_HEADS 512u
#define UIH_MOST 3072u /* vertices of one draw */
#define UIH_FAR 768.0f /* px: a way longer than this is another thing, or a jump */
#define UIH_AGREE 8.0f /* px: as far as the last one that moved */
#define UIH_STILL 0.25f
typedef struct {
    uint64_t id;     /* shaders, texture, vertices, texture coordinates: the same thing as far as anybody can tell */
    uint32_t at, n;  /* its vertices in the list's memory */
    uint32_t next;   /* the next one of the same head, + 1 */
    float c[2], s[2]; /* its first vertices' middle on the screen and what they span there: pixels of 1280x720 */
    float m[16];
    uint32_t cut[4]; /* its scissor */
    bool taken;
} UiThing;
typedef struct {
    UiThing t[UIH_THINGS];
    uint32_t head[UIH_HEADS], tail[UIH_HEADS]; /* + 1 */
    float (*v)[12];
    uint32_t n, at;
} UiList;
static UiList *g_uih; /* two: the last frame's, and this one's as it comes */
static uint32_t g_uih_now;
static float g_uih_way[2]; /* how far the last draw that moved went: a window's parts go together */
static uint32_t g_uih_seq; /* (sf289) the thing after the one the draw before was in the last frame: most likely what this draw was; UIH_LOST: that draw was nobody there */
#define UIH_LOST 0xFFFFFFFFu
static float (*g_uih_out)[12];
volatile uint32_t g_o2n_ui_n[6];
uint32_t g_o2n_ui_what, g_o2n_ui_cut[4];

static bool uih_ready(void)
{
    static bool tried;
    if (g_uih || tried) {
        return g_uih != NULL;
    }
    tried = true;
    UiList *l = calloc(2, sizeof(UiList));
    float (*v)[12] = aligned_alloc(64, (size_t)(2u * UIH_VERTICES + UIH_MOST) * O2N_UI_STRIDE);
    if (!l || !v) {
        free(l);
        free(v);
        return false;
    }
    l[0].v = v;
    l[1].v = v + UIH_VERTICES;
    g_uih_out = v + 2u * UIH_VERTICES;
    g_uih = l;
    return true;
}

/* n vertices out of the game's memory, which the CPU does not cache: in wide loads (nvn_dk.c rc_copy_wide). */
static void uih_copy(float *dst, const uint8_t *src, uint32_t n)
{
    uint32_t left = n * O2N_UI_STRIDE / 16u;
    uint8_t *d = (uint8_t *)dst;
    for (; left >= 4u; left -= 4u, src += 64, d += 64) {
        vst1q_u8_x4(d, vld1q_u8_x4(src));
    }
    for (; left; left--, src += 16, d += 16) {
        vst1q_u8(d, vld1q_u8(src));
    }
}

static uint64_t uih_mix(uint64_t h, uint64_t x)
{
    h ^= x;
    h *= 0x9E3779B97F4A7C15ull;
    return h ^ h >> 29;
}

/* A vertex's place through a matrix (columns), clip space. */
static void uih_place(const float *m, const float *p, float o[4])
{
    for (uint32_t k = 0; k < 4u; k++) {
        o[k] = p[0] * m[k] + p[1] * m[4u + k] + p[2] * m[8u + k] + p[3] * m[12u + k];
    }
}

/* The inverse of a matrix in columns; false: it has none. */
static bool uih_inverse(const float *m, float *o)
{
    double a[4][8];
    for (uint32_t r = 0; r < 4u; r++) {
        for (uint32_t c = 0; c < 4u; c++) {
            a[r][c] = (double)m[c * 4u + r];
            a[r][4u + c] = r == c ? 1.0 : 0.0;
        }
    }
    for (uint32_t c = 0; c < 4u; c++) {
        uint32_t p = c;
        for (uint32_t r = c + 1u; r < 4u; r++) {
            p = __builtin_fabs(a[r][c]) > __builtin_fabs(a[p][c]) ? r : p;
        }
        if (!(__builtin_fabs(a[p][c]) > 1e-12)) {
            return false;
        }
        for (uint32_t k = 0; k < 8u; k++) {
            const double x = a[p][k];
            a[p][k] = a[c][k];
            a[c][k] = x;
        }
        const double d = 1.0 / a[c][c];
        for (uint32_t k = 0; k < 8u; k++) {
            a[c][k] *= d;
        }
        for (uint32_t r = 0; r < 4u; r++) {
            const double f = a[r][c];
            for (uint32_t k = 0; r != c && k < 8u; k++) {
                a[r][k] -= f * a[c][k];
            }
        }
    }
    for (uint32_t r = 0; r < 4u; r++) {
        for (uint32_t c = 0; c < 4u; c++) {
            o[c * 4u + r] = (float)a[r][4u + c];
        }
    }
    return true;
}

/* What thing t was in the last frame. The interface is drawn in the same order from frame to frame: after a draw that was thing k there most likely comes thing k + 1. Where the order does not say it (something came
   or went), it is the same thing at the same place, or one that went as far as the last one that moved; or the only one of its kind that did not go further than it is large. A letter or a digit that is elsewhere now
   without any of that is another one: a number that went from 12 to 21, a line of text in another one's place. (sf289; before, the one whose way was most like the draw before's: things that stood still were taken for
   their twins when something before them moved, and new text was drawn between the old letters' places and its own.) */
static UiThing *uih_partner(const UiList *l, UiList *was, const UiThing *t, uint32_t h)
{
    if (g_uih_seq < was->n) {
        UiThing *const o = &was->t[g_uih_seq];
        const float x = t->c[0] - o->c[0], y = t->c[1] - o->c[1];
        if (!o->taken && o->id == t->id && x * x + y * y < UIH_FAR * UIH_FAR) {
            return o;
        }
    }
    UiThing *along = NULL, *lone = NULL;
    float least = INFINITY;
    uint32_t many = 0, mine = 0;
    for (uint32_t i = was->head[h]; i; i = was->t[i - 1u].next) {
        UiThing *const o = &was->t[i - 1u];
        if (o->id != t->id) {
            continue;
        }
        many++;
        if (o->taken) {
            continue;
        }
        const float x = t->c[0] - o->c[0], y = t->c[1] - o->c[1], wx = x - g_uih_way[0], wy = y - g_uih_way[1], off = wx * wx + wy * wy;
        if (x * x + y * y < UIH_STILL * UIH_STILL) {
            return o;
        }
        if (off < least) {
            least = off;
            along = o;
        }
        lone = o;
    }
    g_o2n_ui_n[5] += many > 1u;
    if (least < UIH_AGREE * UIH_AGREE) {
        return along;
    }
    for (uint32_t i = l->head[h]; i; i = l->t[i - 1u].next) {
        mine += l->t[i - 1u].id == t->id;
    }
    if (many != 1u || mine != 1u || !lone) {
        return NULL;
    }
    const float x = fabsf(t->c[0] - lone->c[0]), y = fabsf(t->c[1] - lone->c[1]), w = t->s[0] > lone->s[0] ? t->s[0] : lone->s[0], g = t->s[1] > lone->s[1] ? t->s[1] : lone->s[1];
    const bool sprite = t->n == 4u, little = w < 64.0f && g < 64.0f; /* a letter: the next one's place is at least its width away */
    return (sprite ? little ? x < 0.8f * w && y < 0.8f * g : (x > y ? x : y) < (w > g ? w : g) : x * x + y * y < UIH_FAR * UIH_FAR) ? lone : NULL;
}

const void *o2n_ui_half(const O2nUiDraw *d)
{
    g_o2n_ui_what = O2N_UI_NEW;
    if (!uih_ready() || !d->m || !d->v || !d->count || d->stride != O2N_UI_STRIDE) {
        return NULL;
    }
    UiList *const l = &g_uih[g_uih_now], *const was = &g_uih[g_uih_now ^ 1u];
    if (l->n >= UIH_THINGS || d->count > UIH_MOST || l->at + d->count > UIH_VERTICES) {
        g_uih_seq = UIH_LOST;
        g_o2n_ui_n[3]++;
        return NULL;
    }
    UiThing *const t = &l->t[l->n];
    float (*const v)[12] = l->v + l->at;
    uih_copy(v[0], d->v, d->count);
    memcpy(t->m, d->m, sizeof(t->m));
    memcpy(t->cut, d->cut, sizeof(t->cut));
    t->at = l->at;
    t->n = d->count;
    t->next = 0;
    t->taken = false;
    uint64_t id = uih_mix(uih_mix(uih_mix(0x6A09E667F3BCC908ull, d->fkey), (uint64_t)d->tex << 32 | d->count), d->prim);
    float lo[2] = {INFINITY, INFINITY}, hi[2] = {-INFINITY, -INFINITY};
    for (uint32_t i = 0; i < d->count; i++) {
        uint64_t w;
        memcpy(&w, &v[i][8], sizeof(w));
        id = uih_mix(id, w);
        if (i < 4u) {
            float p[4];
            uih_place(t->m, v[i], p);
            for (uint32_t k = 0; k < 2u; k++) {
                const float x = p[k] / p[3] * (k ? 360.0f : 640.0f);
                lo[k] = x < lo[k] ? x : lo[k];
                hi[k] = x > hi[k] ? x : hi[k];
            }
        }
    }
    t->id = id;
    for (uint32_t k = 0; k < 2u; k++) {
        t->c[k] = (lo[k] + hi[k]) * 0.5f;
        t->s[k] = hi[k] - lo[k];
    }
    l->at += d->count;
    l->n++;
    const uint32_t h = (uint32_t)(id >> 32) % UIH_HEADS;
    if (l->tail[h]) {
        l->t[l->tail[h] - 1u].next = l->n;
    } else {
        l->head[h] = l->n;
    }
    l->tail[h] = l->n;
    UiThing *const best = uih_partner(l, was, t, h);
    if (!best) {
        g_uih_seq = UIH_LOST;
        g_o2n_ui_n[2]++;
        return NULL;
    }
    best->taken = true;
    g_uih_seq = (uint32_t)(best - was->t) + 1u;
    const float gone[2] = {t->c[0] - best->c[0], t->c[1] - best->c[1]};
    if (gone[0] * gone[0] + gone[1] * gone[1] > UIH_STILL * UIH_STILL) { /* what stands still between a window's parts says nothing about them */
        g_uih_way[0] = gone[0];
        g_uih_way[1] = gone[1];
    }
    const float (*const u)[12] = (const float (*)[12])(was->v + best->at);
    const bool same = !memcmp(best->m, t->m, sizeof(t->m));
    float back[16];
    if (!same && !uih_inverse(t->m, back)) {
        return NULL;
    }
    float far_ = 0.0f, fade = 0.0f;
    for (uint32_t i = 0; i < d->count; i++) {
        float p[4] = {u[i][0], u[i][1], u[i][2], u[i][3]};
        if (!same) { /* where it was then, as this frame's matrix would have it */
            float c[4];
            uih_place(best->m, p, c);
            uih_place(back, c, p);
        }
        float *const o = g_uih_out[i];
        for (uint32_t k = 0; k < 4u; k++) {
            o[k] = (p[k] + v[i][k]) * 0.5f;
            o[4u + k] = (u[i][4u + k] + v[i][4u + k]) * 0.5f;
            const float a = fabsf(p[k] - v[i][k]), b = fabsf(u[i][4u + k] - v[i][4u + k]);
            far_ = a > far_ ? a : far_;
            fade = b > fade ? b : fade;
        }
        memcpy(o + 8, v[i] + 8, 4u * sizeof(float));
    }
    if (!(far_ > 0.01f) && !(fade > 0.002f)) { /* a hundredth of a pixel, half a step of a colour */
        g_o2n_ui_n[0]++;
        g_o2n_ui_what = O2N_UI_STILL;
        return NULL;
    }
    g_o2n_ui_n[1]++;
    g_o2n_ui_what = O2N_UI_MOVED;
    for (uint32_t k = 0; k < 4u; k++) { /* a window that slides takes its scissor along: with the new one alone the picture half way lost a strip on the side it goes away from */
        g_o2n_ui_cut[k] = best->cut[2] ? (best->cut[k] + t->cut[k] + (k >> 1)) / 2u : t->cut[k];
    }
    return g_uih_out;
}

static void uih_empty(UiList *l)
{
    memset(l->head, 0, sizeof(l->head));
    memset(l->tail, 0, sizeof(l->tail));
    l->n = l->at = 0;
}

void o2n_ui_next(void)
{
    if (!g_uih) {
        return;
    }
    g_uih_now ^= 1u;
    uih_empty(&g_uih[g_uih_now]);
    g_uih_way[0] = g_uih_way[1] = 0.0f;
    g_uih_seq = 0;
    g_o2n_ui_n[4]++;
}

void o2n_ui_forget(void)
{
    if (g_uih) {
        uih_empty(&g_uih[0]);
        uih_empty(&g_uih[1]);
        g_uih_way[0] = g_uih_way[1] = 0.0f;
        g_uih_seq = 0;
    }
}
