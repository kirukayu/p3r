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

void o2n_ui_more(uint32_t word, const uint32_t cut[4])
{
    if (!g_o2n_ui_look || g_uir_at <= 40u || g_uir_at + 32u > UIR_BYTES) {
        return;
    }
    const uint32_t h[8] = {0xFFFFFFFEu, word, cut[0], cut[1], cut[2], cut[3], 0, 0};
    memcpy(g_uir + g_uir_at, h, sizeof(h));
    g_uir_at += sizeof(h);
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
#define UIH_SLIDES 0.35f /* (7.32) so much of its texture a quad has and more, for that to slide under it; less: a letter out of a font's picture, and the next one is another letter */
#define UIH_MASKS 32u
#define UIH_JUMP 56.0f /* (7.32) px of 1280x720: an edge that goes farther in one frame has to have been on its way there in the frame before */
#define UIH_FASTER 6.0f /* ... at a sixth of this speed or more */
typedef struct {
    uint64_t id;     /* shaders, texture, vertices, texture coordinates: the same thing as far as anybody can tell */
    uint64_t kin;    /* (7.32) the same without the texture coordinates */
    uint32_t at, n;  /* its vertices in the list's memory */
    uint32_t next;   /* the next one of the same head, + 1 */
    float c[2], s[2]; /* its first vertices' middle on the screen and what they span there: pixels of 1280x720 */
    float m[16];
    uint32_t cut[4]; /* its scissor */
    float slid[2];   /* (7.32) how far its texture has gone on under it since the last frame */
    float went[4];   /* (7.32) how far its left, top, right and bottom went since then */
    float box[4];    /* (7.32) of a mask, what shows through one, what wipes them: where it lies, inside its scissor: left, top, right, bottom, pixels of 1280x720 */
    float q[4][2];   /* ... and of four vertices alone: its corners, one after the other round it */
    uint8_t kind, what;
    bool quad, taken;
} UiThing;
typedef struct {
    UiThing t[UIH_THINGS];
    uint32_t head[UIH_HEADS], tail[UIH_HEADS]; /* + 1 */
    float (*v)[12];
    uint32_t n, at;
    uint32_t strangers; /* (7.32) of what shows through masks: so many are new */
} UiList;
static UiList *g_uih; /* two: the last frame's, and this one's as it comes */
static uint32_t g_uih_now;
static float g_uih_way[2]; /* how far the last draw that moved went: a window's parts go together */
static uint32_t g_uih_seq; /* (sf289) the thing after the one the draw before was in the last frame: most likely what this draw was; UIH_LOST: that draw was nobody there */
#define UIH_LOST 0xFFFFFFFFu
static float (*g_uih_out)[12];
/* (7.32) This frame's masks since the last wipe: [0] where they are now, though they have moved or are new, [1] half way. */
static float g_uih_mask[2][UIH_MASKS][4];
static uint32_t g_uih_mask_n[2];
volatile uint32_t g_o2n_uie_masks[3];
volatile uint32_t g_o2n_uie_jumps[2]; /* (7.32) things that jumped; of them masks */
volatile uint32_t g_o2n_uie_jump = 1; /* 0: as in 7.31 */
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

/* (7.32) Everything of a draw's place that the masks ask for. */
static void uih_shape(UiThing *t, const float (*v)[12])
{
    float *const b = t->box;
    b[0] = b[1] = INFINITY;
    b[2] = b[3] = -INFINITY;
    t->quad = t->n == 4u;
    for (uint32_t i = 0; i < t->n; i++) {
        float p[4];
        uih_place(t->m, v[i], p);
        const float x = 640.0f + p[0] / p[3] * 640.0f, y = 360.0f - p[1] / p[3] * 360.0f;
        b[0] = x < b[0] ? x : b[0];
        b[1] = y < b[1] ? y : b[1];
        b[2] = x > b[2] ? x : b[2];
        b[3] = y > b[3] ? y : b[3];
        if (t->quad) {
            t->q[i][0] = x;
            t->q[i][1] = y;
        }
    }
    if (t->quad) { /* round it: whoever comes across from the first corner goes to the third place */
        const float(*const q)[2] = (const float(*)[2])t->q;
        uint32_t far_ = 1u;
        for (uint32_t k = 1; k < 4u; k++) { /* the two others lie on either side of the line to it */
            const uint32_t a = k == 1u ? 2u : 1u, c = k == 3u ? 2u : 3u;
            const float x = q[k][0] - q[0][0], y = q[k][1] - q[0][1], da = x * (q[a][1] - q[0][1]) - y * (q[a][0] - q[0][0]), dc = x * (q[c][1] - q[0][1]) - y * (q[c][0] - q[0][0]);
            far_ = da * dc < 0.0f ? k : far_;
        }
        const float s[2] = {t->q[far_][0], t->q[far_][1]};
        memcpy(t->q[far_], t->q[2], sizeof(s));
        memcpy(t->q[2], s, sizeof(s));
    }
    if (t->cut[2]) {
        b[0] = b[0] > (float)t->cut[0] ? b[0] : (float)t->cut[0];
        b[1] = b[1] > (float)t->cut[1] ? b[1] : (float)t->cut[1];
        b[2] = b[2] < (float)t->cut[2] ? b[2] : (float)t->cut[2];
        b[3] = b[3] < (float)t->cut[3] ? b[3] : (float)t->cut[3];
    }
}

static bool uih_meet(const float a[4], const float b[4])
{
    return a[0] < b[2] && b[0] < a[2] && a[1] < b[3] && b[1] < a[3];
}

/* Does the quad lie over all of the box, a pixel and a half inside? Then it is no matter for what shows there whether the one is a little farther on than the other. */
static bool uih_covers(const UiThing *t, const float b[4])
{
    if (!t->quad || (t->cut[2] && (b[0] < (float)t->cut[0] || b[1] < (float)t->cut[1] || b[2] > (float)t->cut[2] || b[3] > (float)t->cut[3]))) {
        return false;
    }
    int side = 0;
    for (uint32_t i = 0; i < 4u; i++) {
        const float *const p = t->q[i], *const o = t->q[(i + 1u) & 3u], x = o[0] - p[0], y = o[1] - p[1], l = sqrtf(x * x + y * y);
        if (!(l > 1.0f)) {
            return false;
        }
        for (uint32_t k = 0; k < 4u; k++) {
            /* (a screen's edge is one of the box's: there is nothing beyond) */
            const float bx = b[k & 1u ? 2 : 0], by = b[k & 2u ? 3 : 1], d = (x * (by - p[1]) - y * (bx - p[0])) / l;
            const int s = d > 0.0f ? 1 : -1;
            const bool rim = (bx <= 0.0f && p[0] <= 0.0f && o[0] <= 0.0f) || (bx >= 1280.0f && p[0] >= 1280.0f && o[0] >= 1280.0f) || (by <= 0.0f && p[1] <= 0.0f && o[1] <= 0.0f) || (by >= 720.0f && p[1] >= 720.0f && o[1] >= 720.0f);
            if (rim) {
                continue;
            }
            side = side ? side : s;
            if (s != side || fabsf(d) < 1.5f) {
                return false;
            }
        }
    }
    return true;
}

static void uih_mask(uint32_t half, const float b[4])
{
    uint32_t *const n = &g_uih_mask_n[half];
    if (*n < UIH_MASKS) {
        memcpy(g_uih_mask[half][(*n)++], b, 4u * sizeof(float));
        return;
    }
    float *const t = g_uih_mask[half][UIH_MASKS - 1u]; /* the last place has the rest together */
    t[0] = b[0] < t[0] ? b[0] : t[0];
    t[1] = b[1] < t[1] ? b[1] : t[1];
    t[2] = b[2] > t[2] ? b[2] : t[2];
    t[3] = b[3] > t[3] ? b[3] : t[3];
}

/* Is there one of these masks under it that it does not lie over whole? */
static bool uih_torn(uint32_t half, const UiThing *t)
{
    for (uint32_t i = 0; i < g_uih_mask_n[half]; i++) {
        if (uih_meet(g_uih_mask[half][i], t->box) && !uih_covers(t, g_uih_mask[half][i])) {
            return true;
        }
    }
    return false;
}

/* The mask that was thing o of the last frame: was somebody seen through it there whom nobody knew from the frame before? He is not known now either, as far as anybody can say. */
static bool uih_strangers(const UiList *was, const UiThing *o)
{
    for (const UiThing *g = o + 1; was->strangers && g < was->t + was->n; g++) { /* (most frames have none) */
        if ((g->kind & O2N_UI_SHOWN) && g->what == O2N_UI_NEW && uih_meet(g->box, o->box) && !uih_covers(g, o->box)) {
            return true;
        }
        if ((g->kind & O2N_UI_WIPE) && uih_covers(g, o->box)) {
            return false;
        }
    }
    return false;
}

/* What a draw leaves of the masks for those behind it. half: it goes half way. */
static void uih_leaves(const UiThing *t, bool half)
{
    if ((t->kind & O2N_UI_SHOWN) && t->what == O2N_UI_NEW) {
        g_uih[g_uih_now].strangers++;
        g_o2n_uie_masks[0] += uih_torn(1u, t);
    }
    for (uint32_t h = 0; (t->kind & O2N_UI_WIPE) && h < 2u; h++) {
        uint32_t k = 0;
        for (uint32_t i = 0; i < g_uih_mask_n[h]; i++) {
            if (!uih_covers(t, g_uih_mask[h][i])) {
                memmove(g_uih_mask[h][k++], g_uih_mask[h][i], 4u * sizeof(float));
            }
        }
        g_uih_mask_n[h] = k;
    }
    if ((t->kind & O2N_UI_MASK) && t->what != O2N_UI_STILL) {
        uih_mask(half, t->box);
    }
}

void o2n_ui_aside(uint32_t kind, const uint32_t cut_[4])
{
    if (!kind || !uih_ready()) {
        return;
    }
    UiList *const l = &g_uih[g_uih_now];
    if (l->n >= UIH_THINGS) {
        return;
    }
    UiThing *const t = &l->t[l->n++];
    memset(t, 0, sizeof(*t)); /* (its number is 0: nobody is taken for it) */
    memcpy(t->cut, cut_, sizeof(t->cut));
    t->kind = (uint8_t)kind;
    t->what = O2N_UI_NEW;
    t->box[2] = t->cut[2] ? (float)t->cut[2] : 1280.0f;
    t->box[3] = t->cut[2] ? (float)t->cut[3] : 720.0f;
    t->box[0] = (float)t->cut[0];
    t->box[1] = (float)t->cut[1];
    uih_leaves(t, false);
}

/* (7.32) A texture that slides under a large quad: the same draw at the same turn, all of its coordinates farther on by the same, and by as much as in the frame before. How far: into slid, whether it counts yet or not. */
static bool uih_slides(const UiList *l, const UiList *was, UiThing *t, const UiThing *o)
{
    if (o->kin != t->kin || o->n != t->n || t->n > 8u || t->n < 3u) {
        return false;
    }
    const float(*const v)[12] = (const float(*)[12])(l->v + t->at), (*const u)[12] = (const float(*)[12])(was->v + o->at);
    const float d[2] = {v[0][8] - u[0][8], v[0][9] - u[0][9]};
    float lo[2] = {INFINITY, INFINITY}, hi[2] = {-INFINITY, -INFINITY};
    for (uint32_t i = 0; i < t->n; i++) {
        for (uint32_t k = 0; k < 2u; k++) {
            const float x = v[i][8u + k];
            if (!(fabsf(x - u[i][8u + k] - d[k]) < 2e-4f)) {
                return false;
            }
            lo[k] = x < lo[k] ? x : lo[k];
            hi[k] = x > hi[k] ? x : hi[k];
        }
    }
    const float far_ = fabsf(d[0]) + fabsf(d[1]);
    if (!(hi[0] - lo[0] > UIH_SLIDES || hi[1] - lo[1] > UIH_SLIDES) || !(far_ > 0.0f && far_ < 0.25f)) {
        return false;
    }
    t->slid[0] = d[0];
    t->slid[1] = d[1];
    return fabsf(d[0] - o->slid[0]) + fabsf(d[1] - o->slid[1]) < 0.35f * far_;
}

/* What thing t was in the last frame. The interface is drawn in the same order from frame to frame: after a draw that was thing k there most likely comes thing k + 1. Where the order does not say it (something came
   or went), it is the same thing at the same place, or one that went as far as the last one that moved; or the only one of its kind that did not go further than it is large. A letter or a digit that is elsewhere now
   without any of that is another one: a number that went from 12 to 21, a line of text in another one's place. (sf289; before, the one whose way was most like the draw before's: things that stood still were taken for
   their twins when something before them moved, and new text was drawn between the old letters' places and its own.) */
static UiThing *uih_partner(const UiList *l, UiList *was, UiThing *t, uint32_t h)
{
    if (g_uih_seq < was->n) {
        UiThing *const o = &was->t[g_uih_seq];
        const float x = t->c[0] - o->c[0], y = t->c[1] - o->c[1];
        if (!o->taken && o->id == t->id && x * x + y * y < UIH_FAR * UIH_FAR) {
            return o;
        }
        if (!o->taken && o->id && x * x + y * y < UIH_FAR * UIH_FAR && uih_slides(l, was, t, o)) { /* (7.32) */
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

/* (7.32) Whether thing t has jumped to where it is from where thing o was: an edge of it went far, and in the frame before it stood, or went another way, or by far not as fast. Whoever was new then (a window that flies in) has no
   frame before. How far its edges went goes into t->went. */
static bool uih_jumps(UiThing *t, const UiThing *o)
{
    float most = 0.0f, now = 0.0f, was = 0.0f, both = 0.0f;
    for (uint32_t k = 0; k < 4u; k++) {
        const float x = t->c[k & 1u] - o->c[k & 1u] + (k & 2u ? 0.5f : -0.5f) * (t->s[k & 1u] - o->s[k & 1u]), a = fabsf(x);
        t->went[k] = x;
        most = a > most ? a : most;
        now += x * x;
        was += o->went[k] * o->went[k];
        both += x * o->went[k];
    }
    return most > UIH_JUMP && o->what != O2N_UI_NEW && !(both > 0.0f && now < UIH_FASTER * UIH_FASTER * was) && g_o2n_uie_jump;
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
    t->kind = (uint8_t)d->kind;
    t->what = O2N_UI_NEW;
    t->quad = false;
    t->slid[0] = t->slid[1] = 0.0f;
    memset(t->went, 0, sizeof(t->went));
    uint64_t id = uih_mix(uih_mix(uih_mix(0x6A09E667F3BCC908ull, d->fkey), (uint64_t)d->tex << 32 | d->count), d->prim);
    t->kin = id;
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
    t->id = id ? id : 1u;
    for (uint32_t k = 0; k < 2u; k++) {
        t->c[k] = (lo[k] + hi[k]) * 0.5f;
        t->s[k] = hi[k] - lo[k];
    }
    if (t->kind) {
        uih_shape(t, (const float(*)[12])v);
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
        uih_leaves(t, false);
        return NULL;
    }
    best->taken = true;
    g_uih_seq = (uint32_t)(best - was->t) + 1u;
    const float gone[2] = {t->c[0] - best->c[0], t->c[1] - best->c[1]};
    if (gone[0] * gone[0] + gone[1] * gone[1] > UIH_STILL * UIH_STILL) { /* what stands still between a window's parts says nothing about them */
        g_uih_way[0] = gone[0];
        g_uih_way[1] = gone[1];
    }
    if (uih_jumps(t, best)) { /* as one that is new, but his place in the order is known */
        g_o2n_uie_jumps[0]++;
        g_o2n_uie_jumps[1] += (t->kind & O2N_UI_MASK) != 0;
        uih_leaves(t, false);
        return NULL;
    }
    const float (*const u)[12] = (const float (*)[12])(was->v + best->at);
    const bool same = !memcmp(best->m, t->m, sizeof(t->m));
    float back[16];
    if (!same && !uih_inverse(t->m, back)) {
        uih_leaves(t, false);
        return NULL;
    }
    const bool slides = t->id != best->id; /* (7.32) */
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
        for (uint32_t k = 8; k < 12u; k++) {
            o[k] = slides ? (u[i][k] + v[i][k]) * 0.5f : v[i][k];
        }
    }
    if (!slides && !(far_ > 0.01f) && !(fade > 0.002f)) { /* a hundredth of a pixel, half a step of a colour */
        g_o2n_ui_n[0]++;
        t->what = O2N_UI_STILL;
        g_o2n_ui_what = O2N_UI_STILL;
        uih_leaves(t, false);
        return NULL;
    }
    g_o2n_ui_n[1]++;
    t->what = O2N_UI_MOVED;
    g_o2n_ui_what = O2N_UI_MOVED;
    /* (7.32) A mask that only gets paler or slides its texture stands where it stood. */
    const bool goes = far_ > 0.01f, waits = goes && (t->kind & O2N_UI_MASK) && uih_strangers(was, best), stays = !waits && (t->kind & O2N_UI_SHOWN) && uih_torn(0u, t);
    if (waits || stays || d->fixed) {
        g_o2n_uie_masks[1] += waits;
        g_o2n_uie_masks[2] += stays;
        uih_leaves(t, false);
        return NULL;
    }
    uih_leaves(t, true);
    for (uint32_t k = 0; k < 4u; k++) { /* a window that slides takes its scissor along: with the new one alone the picture half way lost a strip on the side it goes away from */
        g_o2n_ui_cut[k] = best->cut[2] ? (best->cut[k] + t->cut[k] + (k >> 1)) / 2u : t->cut[k];
    }
    return g_uih_out;
}

static void uih_empty(UiList *l)
{
    memset(l->head, 0, sizeof(l->head));
    memset(l->tail, 0, sizeof(l->tail));
    l->n = l->at = l->strangers = 0;
    g_uih_mask_n[0] = g_uih_mask_n[1] = 0;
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
