/* facecut (P3R fork, sf349; made and checked in notes/lean/faces): see facecut.h. Two things differ from notes/lean/faces/facecut.c, which makes the same pieces to the bit (12 million random questions): its workspace, 20 KiB, is
   static, not on the stack (one thread calls it, portrait.c); and it does less: cells are taken eight and sixteen at a time, bands and columns beside the quad are not walked over, a term that can no longer matter is not looked at. A shadow's
   plan was 450,000 instructions of the console's processor and is 140,000, a quad's of the banner 180,000 and 50,000. */
#include "facecut.h"
#include <math.h>
#include <string.h>
#ifndef TILE
#define TILE 16u
#endif
#define COLS 256u /* 2048 pixels */

/* One mask along both axes: for each column of tiles the cells it reads (worked out once), and for the band in hand the bits of each cell column. A texture that repeats has its row twice in `row`, so that no cell's number needs a division. */
#define MANY 0xFFu
typedef struct {
    const FcMask *m;
    bool wrap;
    uint8_t lo[COLS], hi[COLS]; /* cells, both inclusive; into `row` */
    uint8_t cut[COLS];          /* how far the eight cells from lo on, a word, are shifted up to lose those behind hi; MANY: there are more than eight ... */
    bool many;                  /* ... somewhere */
    uint8_t row[2u * FC_CELLS + 8u];
} Axis;
typedef uint8_t Cells __attribute__((vector_size(16)));
#define EVERY 0x0101010101010101ull /* times a cell's bits: these in each of eight cells */

static bool sound(const FcMask *m)
{
    return m->cell && m->w >= FC_CELL && m->h >= FC_CELL && !(m->w % FC_CELL) && !(m->h % FC_CELL) && m->w <= FC_CELL * FC_CELLS && m->h <= FC_CELL * FC_CELLS;
}

/* The cells a run of pixels [a, b) of a quad that begins at `at` and is `size` long reads along one axis, for a texture read at x * scale + off (x from 0 to 1 along the quad): the filter's two texels round the first and the last pixel's middle, one more
   to each side for rounding, and `loose`. n: the texture's cells. Outside [0, 1) the edge's texel goes on, or the texture comes again. */
static void reach(float a, float b, float at, float size, float scale, float off, float loose, uint32_t texels, bool wrap, int32_t *lo, int32_t *hi)
{
    const int32_t n = (int32_t)(texels / FC_CELL);
    const float t = (float)texels, u0 = ((a + 0.5f - at) / size * scale + off - loose) * t - 0.5f, u1 = ((b - 0.5f - at) / size * scale + off + loose) * t - 0.5f;
    int32_t x0 = (int32_t)floorf((floorf(u0) - 1.0f) * (1.0f / FC_CELL)), x1 = (int32_t)floorf((floorf(u1) + 2.0f) * (1.0f / FC_CELL));
    if (!wrap) {
        x0 = x0 < 0 ? 0 : x0 >= n ? n - 1 : x0;
        x1 = x1 < 0 ? 0 : x1 >= n ? n - 1 : x1;
    } else if (x1 - x0 >= n) {
        x0 = 0;
        x1 = n - 1;
    } else {
        const int32_t k = (x0 % n + n) % n;
        x1 = k + (x1 - x0); /* under 2 n */
        x0 = k;
    }
    *lo = x0;
    *hi = x1;
}
/* The game's shared samplers are anisotropic (8x): where a pixel covers more texels along one axis than along the other, the filter reads several places along the longer one, this many texels to either side of the middle. along, across: texels a pixel. */
static float spread(float along, float across)
{
    const float b = across > 1.0f ? across : 1.0f;
    return along > b ? 0.5f * (along - b) : 0.0f;
}
static float wide_x(const FcMask *m, float w, float h, float su, float sv)
{
    return spread((float)m->w * su / w, (float)m->h * sv / h) / (float)m->w;
}
static float wide_y(const FcMask *m, float w, float h, float su, float sv)
{
    return spread((float)m->h * sv / h, (float)m->w * su / w) / (float)m->h;
}
static void axis_cols(Axis *x, const FcMask *m, bool wrap, float at, float size, float scale, float off, float loose, float left, float right)
{
    x->m = m;
    x->wrap = wrap;
    x->many = false;
    for (uint32_t c = (uint32_t)left / TILE; (float)(c * TILE) < right; c++) {
        int32_t lo, hi;
        reach(fmaxf((float)(c * TILE), left), fminf((float)(c * TILE + TILE), right), at, size, scale, off, loose, m->w, wrap, &lo, &hi);
        x->lo[c] = (uint8_t)lo;
        x->hi[c] = (uint8_t)hi;
        x->cut[c] = (uint8_t)(hi - lo < 8 ? 56 - 8 * (hi - lo) : (int32_t)MANY);
        x->many |= hi - lo >= 8;
    }
}
static void axis_row(const Axis *x, uint8_t *row, float y0, float y1, float at, float size, float scale, float off, float loose)
{
    const uint32_t n = x->m->h / FC_CELL, w = x->m->w / FC_CELL;
    int32_t lo, hi;
    reach(y0, y1, at, size, scale, off, loose, x->m->h, x->wrap, &lo, &hi);
    uint32_t y = (uint32_t)lo % n;
    memset(row, 0, w);
    for (int32_t k = lo; k <= hi; k++, y = y + 1u < n ? y + 1u : 0u) {
        const uint8_t *r = x->m->cell + y * w;
        uint32_t i = 0;
        for (; i + 16u <= w; i += 16u) {
            Cells a, b;
            memcpy(&a, row + i, 16);
            memcpy(&b, r + i, 16);
            a |= b;
            memcpy(row + i, &a, 16);
        }
        for (; i < w; i++) {
            row[i] |= r[i];
        }
    }
    if (x->wrap) {
        memcpy(row + w, row, w);
    }
}
static void axis_band(Axis *x, float y0, float y1, float at, float size, float scale, float off, float loose)
{
    axis_row(x, x->row, y0, y1, at, size, scale, off, loose);
}
static inline uint64_t axis_word(const Axis *x, uint32_t c)
{
    uint64_t v;
    memcpy(&v, x->row + x->lo[c], 8);
    return v << x->cut[c]; /* not for MANY */
}
static inline uint8_t axis_at(const Axis *x, uint32_t c)
{
    if (__builtin_expect(x->many, 0) && x->cut[c] == MANY) {
        uint8_t v = 0;
        for (uint32_t i = x->lo[c]; i <= x->hi[c]; i++) {
            v |= x->row[i];
        }
        return v;
    }
    uint64_t v = axis_word(x, c);
    v |= v >> 32;
    v |= v >> 16;
    return (uint8_t)(v | v >> 8);
}
/* Has one of the cells one of these bits? */
static inline bool axis_has(const Axis *x, uint32_t c, uint8_t bits)
{
    return __builtin_expect(x->many, 0) ? (axis_at(x, c) & bits) != 0 : (axis_word(x, c) & bits * EVERY) != 0;
}

/* A layer that is there: a window with nothing in it (a portrait without a mouth of its own has 0 to 0 and a scale of 1e8) is none. */
static bool layer_on(const FcQuad *q, uint32_t i)
{
    return q->layer[i].cell && !(q->win[i].u1 <= q->win[i].u) && !(q->win[i].v1 <= q->win[i].v);
}

static bool quad_sound(const FcQuad *q)
{
    const float w = q->x1 - q->x0, h = q->y1 - q->y0;
    if (!(w >= 16.0f && w <= 4096.0f && h >= 16.0f && h <= 4096.0f && fabsf(q->x0) < 8192.0f && fabsf(q->y0) < 8192.0f) || !sound(&q->base) || !q->w || !q->h || q->w > COLS * TILE || q->h > 2048u) {
        return false;
    }
    for (uint32_t i = 0; i < 2u; i++) {
        const FcWindow *o = &q->win[i];
        if (layer_on(q, i) &&
            (!sound(&q->layer[i]) || !(o->su > 0.0f && o->su < 1024.0f && o->sv > 0.0f && o->sv < 1024.0f && o->u >= 0.0f && o->u <= 1.0f && o->v >= 0.0f && o->v <= 1.0f && o->u1 >= o->u && o->u1 <= 1.0f && o->v1 >= o->v && o->v1 <= 1.0f))) {
            return false;
        }
    }
    return (!q->glow.cell || sound(&q->glow)) && (!q->shard.cell || (q->glow.cell && sound(&q->shard) && fabsf(q->shift[0]) <= 1.0f && fabsf(q->shift[1]) <= 1.0f && fabsf(q->shift[2]) <= 1.0f && q->slack >= 0.0f && q->slack < 0.25f));
}

/* A quad with its masks' columns worked out. */
typedef struct {
    const FcQuad *q;
    float left, right; /* its columns on the target */
    uint32_t from, to; /* the same in tiles, to exclusive */
    uint32_t in[2][2]; /* the layers' windows: from, to exclusive */
    Axis base, layer[2], glow, shard; /* shard: red, green and blue of its three places in one row */
} Face;
#define LOOSE 1e-6f
#define EDGE 1e-5f
static void face_begin(Face *f, const FcQuad *q)
{
    const float w = q->x1 - q->x0, h = q->y1 - q->y0;
    f->q = q;
    f->left = fmaxf(floorf(q->x0), 0.0f);
    f->right = fminf(ceilf(q->x1), (float)q->w);
    f->from = f->to = 0;
    if (f->left >= f->right) {
        return;
    }
    f->from = (uint32_t)f->left / TILE;
    f->to = ((uint32_t)f->right + TILE - 1u) / TILE;
    axis_cols(&f->base, &q->base, false, q->x0, w, 1.0f, 0.0f, LOOSE + wide_x(&q->base, w, h, 1.0f, 1.0f), f->left, f->right);
    for (uint32_t i = 0; i < 2u; i++) {
        const FcWindow *o = &q->win[i];
        if (!layer_on(q, i)) {
            continue;
        }
        axis_cols(&f->layer[i], &q->layer[i], false, q->x0, w, o->su, -o->u * o->su, LOOSE * o->su + wide_x(&q->layer[i], w, h, o->su, o->sv), f->left, f->right);
        f->in[i][0] = f->to;
        f->in[i][1] = f->from;
        for (uint32_t c = f->from; c < f->to; c++) {
            const float u0 = (fmaxf((float)(c * TILE), f->left) + 0.5f - q->x0) / w, u1 = (fminf((float)(c * TILE + TILE), f->right) - 0.5f - q->x0) / w;
            if (u1 >= o->u - EDGE && u0 < o->u1 + EDGE) { /* they stand in a row */
                f->in[i][0] = c < f->in[i][0] ? c : f->in[i][0];
                f->in[i][1] = c + 1u;
            }
        }
    }
    if (q->glow.cell) {
        axis_cols(&f->glow, &q->glow, false, q->x0, w, 1.0f, 0.0f, LOOSE + wide_x(&q->glow, w, h, 1.0f, 1.0f), f->left, f->right);
    }
    if (q->shard.cell) {
        axis_cols(&f->shard, &q->shard, true, q->x0, w, 1.0f, 0.0f, LOOSE + wide_x(&q->shard, w, h, 1.0f, 1.0f), f->left, f->right);
    }
}

/* One band of tiles, y to y1: each column's class; low: whether the base's alpha may be under a half there. */
static void face_band(Face *f, uint32_t y, uint32_t y1, uint8_t cls[COLS], uint8_t low[COLS])
{
    const FcQuad *q = f->q;
    const float w = q->x1 - q->x0, h = q->y1 - q->y0, a = fmaxf((float)y, floorf(q->y0)), b = fminf((float)y1, ceilf(q->y1));
    memset(cls, 0, COLS);
    memset(low, 1, COLS);
    if (a >= b || f->left >= f->right) {
        return;
    }
    axis_band(&f->base, a, b, q->y0, h, 1.0f, 0.0f, LOOSE + wide_y(&q->base, w, h, 1.0f, 1.0f));
    const float v0 = (a + 0.5f - q->y0) / h, v1 = (b - 0.5f - q->y0) / h;
    bool on[2];
    for (uint32_t i = 0; i < 2u; i++) {
        const FcWindow *o = &q->win[i];
        on[i] = layer_on(q, i) && v1 >= o->v - EDGE && v0 < o->v1 + EDGE;
        if (on[i]) {
            axis_band(&f->layer[i], a, b, q->y0, h, o->sv, -o->v * o->sv, LOOSE * o->sv + wide_y(&q->layer[i], w, h, o->su, o->sv));
        }
    }
    if (q->glow.cell) {
        axis_band(&f->glow, a, b, q->y0, h, 1.0f, 0.0f, LOOSE + wide_y(&q->glow, w, h, 1.0f, 1.0f));
    }
    if (q->shard.cell) { /* each colour is read at a place of its own along v: that colour's bit out of each */
        uint8_t one[2u * FC_CELLS];
        const uint32_t n = 2u * (q->shard.w / FC_CELL);
        memset(f->shard.row, 0, n);
        for (uint32_t k = 0; k < 3u; k++) {
            axis_row(&f->shard, one, a, b, q->y0, h, 1.0f, q->shift[k], LOOSE + q->slack + wide_y(&q->shard, w, h, 1.0f, 1.0f));
            for (uint32_t i = 0; i < n; i++) {
                f->shard.row[i] |= one[i] & (uint8_t)(FC_R << k);
            }
        }
    }
    _Static_assert(FC_ANY == 1 && FC_LOW == 2 && FC_RIM == 4 && FC_FIG == 1 && FC_EDGE == 2 && FC_L1 == 2 * FC_L0, "the bits of a cell and of a class");
    uint8_t under[COLS]; /* a colour in the base, whatever its alpha */
    for (uint32_t c = f->from; c < f->to; c++) {
        const uint8_t m = axis_at(&f->base, c);
        cls[c] = (uint8_t)((m & FC_ANY) | (m >> 1 & FC_EDGE));
        low[c] = m >> 1 & 1u;
        under[c] = m & (FC_R | FC_G | FC_B);
    }
    for (uint32_t i = 0; i < 2u; i++) {
        for (uint32_t c = f->in[i][0]; on[i] && c < f->in[i][1]; c++) {
            cls[c] |= axis_has(&f->layer[i], c, FC_ANY) ? (uint8_t)(FC_L0 << i) : 0;
        }
    }
    for (uint32_t c = f->from; q->glow.cell && c < f->to; c++) {
        uint8_t k = cls[c] | (axis_has(&f->glow, c, FC_R | FC_G | FC_B) ? FC_GLOW : 0);
        k |= q->shard.cell && axis_has(&f->shard, c, FC_R | FC_G | FC_B) ? FC_SHARD : 0;
        cls[c] = k && under[c] ? k | FC_FIG : k; /* a colour under alpha 0: the glow lies over it */
    }
}

typedef struct {
    uint32_t n;
    uint64_t price;
    struct {
        uint16_t a, b;
        uint8_t cls;
    } s[COLS];
} Spans;
static void spans_copy(Spans *to, const Spans *from)
{
    to->n = from->n;
    to->price = from->price;
    memcpy(to->s, from->s, from->n * sizeof(from->s[0]));
}
/* A strip's pieces: runs of one class, next ones joined where that costs less than one more draw. c, cols: the columns that can have a class. */
static void spans(const uint8_t cls[COLS], uint32_t c, uint32_t cols, uint32_t high, const uint16_t cost[FC_CLASSES], uint32_t piece, Spans *o)
{
    const uint64_t px = (uint64_t)TILE * high;
    o->n = 0;
    while (c < cols) {
        uint32_t e = c + 1u;
        while (e < cols && cls[e] == cls[c]) {
            e++;
        }
        if (cls[c]) {
            o->s[o->n].a = (uint16_t)c;
            o->s[o->n].b = (uint16_t)e;
            o->s[o->n++].cls = cls[c];
            while (o->n > 1u) {
                const uint32_t i = o->n - 2u, j = o->n - 1u;
                const uint8_t k = o->s[i].cls | o->s[j].cls;
                const uint64_t one = (uint64_t)(o->s[j].b - o->s[i].a) * cost[k] * px, two = ((uint64_t)(o->s[i].b - o->s[i].a) * cost[o->s[i].cls] + (uint64_t)(o->s[j].b - o->s[j].a) * cost[o->s[j].cls]) * px + piece;
                if (one > two) {
                    break;
                }
                o->s[i].b = o->s[j].b;
                o->s[i].cls = k;
                o->n--;
            }
        }
        c = e;
    }
    o->price = 0;
    for (uint32_t i = 0; i < o->n; i++) {
        o->price += (uint64_t)(o->s[i].b - o->s[i].a) * cost[o->s[i].cls] * px + piece;
    }
}

/* The bands from the top down, gathered into strips: a band joins the strip above it where one layout for both costs no more than two. A strip has the whole width and its pieces lie side by side: no two pieces ever overlap. */
typedef struct {
    uint32_t w, h, c0, c1, from, n, piece; /* c0, c1: the columns of tiles that can have a class, c1 exclusive */
    const uint16_t *cost;
    FcRect *out;
    uint8_t cls[COLS];
    Spans now;
} Strips;
static void strips_begin(Strips *s, uint32_t w, uint32_t h, uint32_t c0, uint32_t c1, const uint16_t *cost, uint32_t piece, FcRect *out)
{
    s->w = w;
    s->h = h;
    s->c0 = c0;
    s->c1 = c1;
    s->from = s->n = 0;
    s->piece = piece;
    s->cost = cost;
    s->out = out;
    s->now.n = 0;
    s->now.price = 0;
    memset(s->cls, 0, COLS);
}
static bool strips_out(Strips *s, uint32_t to)
{
    for (uint32_t i = 0; i < s->now.n; i++) {
        if (s->n == FC_RECTS) {
            return false;
        }
        const uint32_t x1 = s->now.s[i].b * TILE;
        s->out[s->n++] = (FcRect){(uint16_t)(s->now.s[i].a * TILE), (uint16_t)s->from, (uint16_t)(x1 < s->w ? x1 : s->w), (uint16_t)to, s->now.s[i].cls};
    }
    return true;
}
static bool strips_add(Strips *s, uint32_t y, const uint8_t cls[COLS])
{
    if (!memcmp(cls + s->c0, s->cls + s->c0, s->c1 - s->c0)) { /* as the strip above: it goes on (the first strip begins empty) */
        for (uint32_t i = 0; i < s->now.n; i++) {
            s->now.price += (uint64_t)(s->now.s[i].b - s->now.s[i].a) * s->cost[s->now.s[i].cls] * TILE * TILE;
        }
        return true;
    }
    static Spans one;
    spans(cls, s->c0, s->c1, TILE, s->cost, s->piece, &one);
    if (y > s->from && s->now.n) { /* an empty strip never pays for what comes under it */
        uint8_t both[COLS];
        static Spans next;
        for (uint32_t c = 0; c < COLS; c += 16u) {
            Cells a, b;
            memcpy(&a, s->cls + c, 16);
            memcpy(&b, cls + c, 16);
            a |= b;
            memcpy(both + c, &a, 16);
        }
        spans(both, s->c0, s->c1, y + TILE - s->from, s->cost, s->piece, &next);
        if (next.price <= s->now.price + one.price) {
            memcpy(s->cls, both, COLS);
            spans_copy(&s->now, &next);
            return true;
        }
        if (!strips_out(s, y)) {
            return false;
        }
    }
    spans_copy(&s->now, &one);
    memcpy(s->cls, cls, COLS);
    s->from = y;
    return true;
}
static int strips_end(Strips *s)
{
    return strips_out(s, s->h) ? (int)s->n : -1;
}
/* The bands a quad from y0 to y1 lies in, *to exclusive. Nothing comes of those in front of it, nor of those behind once its last strip has ended (s.now.n is 0). */
static void bands(float y0, float y1, uint32_t h, uint32_t *from, uint32_t *to)
{
    const float a = fmaxf(floorf(y0), 0.0f), b = fminf(ceilf(y1), (float)h);
    *from = *to = 0;
    if (a < b) {
        *from = (uint32_t)a / TILE * TILE;
        *to = (uint32_t)b;
    }
}

int fc_plan(const FcQuad *q, bool shadow, const FcQuad *over, const uint16_t cost[FC_CLASSES], uint32_t piece, FcRect out[FC_RECTS])
{
    if (!quad_sound(q) || (over && (!quad_sound(over) || over->w != q->w || over->h != q->h))) {
        return -1;
    }
    uint8_t cls[COLS], low[COLS];
    uint32_t under[2] = {COLS, 0}; /* the columns that lie wholly in the portrait's quad */
    static Strips s;
    static Face f, o;
    face_begin(&f, q);
    strips_begin(&s, q->w, q->h, f.from, f.to, cost, piece, out);
    if (over) {
        /* only where its alpha is 1 matters here */
        o.q = over;
        o.left = fmaxf(floorf(over->x0), 0.0f);
        o.right = fminf(ceilf(over->x1), (float)over->w);
        if (o.left < o.right) {
            axis_cols(&o.base, &over->base, false, over->x0, over->x1 - over->x0, 1.0f, 0.0f, LOOSE + wide_x(&over->base, over->x1 - over->x0, over->y1 - over->y0, 1.0f, 1.0f), o.left, o.right);
        }
        for (uint32_t c = f.from; c < f.to; c++) {
            if ((float)(c * TILE) >= over->x0 && (float)(c * TILE + TILE) <= over->x1) {
                under[0] = c < under[0] ? c : under[0];
                under[1] = c + 1u;
            }
        }
    }
    uint32_t from, to;
    bands(q->y0, q->y1, q->h, &from, &to);
    for (uint32_t y = from; y < to || (s.now.n && y < q->h); y += TILE) {
        const uint32_t y1 = y + TILE < q->h ? y + TILE : q->h;
        face_band(&f, y, y1, cls, low);
        const bool hides = shadow && over && (float)y >= over->y0 && (float)y1 <= over->y1 && o.left < o.right;
        if (hides) {
            axis_band(&o.base, (float)y, (float)y1, over->y0, over->y1 - over->y0, 1.0f, 0.0f, LOOSE + wide_y(&over->base, over->x1 - over->x0, over->y1 - over->y0, 1.0f, 1.0f));
        }
        for (uint32_t c = f.from; shadow && c < f.to; c++) {
            /* where the base's alpha is a half and more the layers change nothing: the shadow is whole there */
            if (cls[c]) {
                /* a tile that lies wholly in the portrait's quad, its alpha 1 in all of it */
                if (hides && c >= under[0] && c < under[1] && !axis_has(&o.base, c, FC_LOW)) {
                    cls[c] = 0;
                } else {
                    cls[c] = (cls[c] & (FC_L0 | FC_L1)) && low[c] ? FC_FIG | FC_L0 | FC_L1 : FC_FIG;
                }
            }
        }
        if (!strips_add(&s, y, cls)) {
            return -1;
        }
    }
    return strips_end(&s);
}

int fc_terms(const float box[4], uint32_t w, uint32_t h, const FcTerm *t, uint32_t n, uint16_t cost, uint32_t piece, FcRect out[FC_RECTS])
{
    const float bw = box[2] - box[0], bh = box[3] - box[1];
    uint32_t groups = 0;
    if (!(bw >= 16.0f && bw <= 4096.0f && bh >= 16.0f && bh <= 4096.0f && fabsf(box[0]) < 8192.0f && fabsf(box[1]) < 8192.0f) || !w || !h || w > COLS * TILE || h > 2048u || !n || n > 8u) {
        return -1;
    }
    for (uint32_t i = 0; i < n; i++) {
        if (!sound(&t[i].m) || !(t[i].su > 0.0f && t[i].su <= 64.0f && t[i].sv > 0.0f && t[i].sv <= 64.0f && fabsf(t[i].ou) < 1e6f && fabsf(t[i].ov) < 1e6f && t[i].loose >= 0.0f && t[i].loose < 0.5f) || t[i].group > 7u) {
            return -1;
        }
        groups |= 1u << t[i].group;
    }
    uint16_t costs[FC_CLASSES] = {0};
    costs[1] = cost;
    static Strips s;
    static Axis x[8];
    const float left = fmaxf(floorf(box[0]), 0.0f), right = fminf(ceilf(box[2]), (float)w);
    const uint32_t c0 = left < right ? (uint32_t)left / TILE : 0u, c1 = left < right ? ((uint32_t)right + TILE - 1u) / TILE : 0u;
    strips_begin(&s, w, h, c0, c1, costs, piece, out);
    /* The terms are asked from the last one down (the caller has the one that holds least there): a group that has one needs no other, and where the last one left of a group has nothing the tile is empty. */
    uint32_t lone = 0; /* terms with no other of their group before them */
    for (uint32_t i = 0, seen = 0; i < n; i++) {
        lone |= (seen >> t[i].group & 1u ? 0u : 1u) << i;
        seen |= 1u << t[i].group;
    }
    for (uint32_t i = 0; i < n && left < right; i++) {
        axis_cols(&x[i], &t[i].m, t[i].wrap, box[0], bw, t[i].su, t[i].ou, t[i].loose + wide_x(&t[i].m, bw, bh, t[i].su, t[i].sv), left, right);
    }
    uint32_t from, to;
    bands(box[1], box[3], h, &from, &to);
    for (uint32_t y = from; y < to || (s.now.n && y < h); y += TILE) {
        const float y0 = fmaxf((float)y, floorf(box[1])), y1 = fminf(fminf((float)(y + TILE), ceilf(box[3])), (float)h);
        uint8_t cls[COLS] = {0};
        uint32_t rows = 0; /* the terms whose row of this band is there */
        for (uint32_t c = c0; y0 < y1 && c < c1; c++) {
            uint32_t has = 0;
            for (uint32_t i = n; i-- > 0;) {
                if (has >> t[i].group & 1u) {
                    continue;
                }
                if (!(rows >> i & 1u)) {
                    axis_band(&x[i], y0, y1, box[1], bh, t[i].sv, t[i].ov, t[i].loose + wide_y(&t[i].m, bw, bh, t[i].su, t[i].sv));
                    rows |= 1u << i;
                }
                if (axis_has(&x[i], c, t[i].bits)) {
                    has |= 1u << t[i].group;
                } else if (lone >> i & 1u) {
                    break;
                }
            }
            cls[c] = has == groups;
        }
        if (!strips_add(&s, y, cls)) {
            return -1;
        }
    }
    return strips_end(&s);
}
