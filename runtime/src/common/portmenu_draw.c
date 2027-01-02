/*
 * P3R fork (12-18): the port menu's drawing (o2n/portmenu.h). Every number of the look is the approved mock's (menu2.html):
 * four blurs that fade out towards the right (2, 6, 14 and 34 px, the last a little more saturated), a dark gradient of
 * 64 % to nothing at 48 % of the width, the same once more low down where the game's button hints are; rows 50 px high and
 * 372 wide from x = 32, groups 20 px apart, the whole list centred; the chosen row a pill of 13 % white, a number's slider
 * 17 % more; text Geist 20 px in #f3f1ee at 82 % (labels), 58 % (values) and 100 % (the chosen row).
 */
#include "o2n/portmenu.h"

#include <string.h>

#include "portmenu_font.h"

#define SRC_W 768u /* the widest blur reads this much of the picture: 38 % of the width + three sigmas */
/* The two small blurs show between 25 and 46 % of the width only: their plane, half the picture's size, covers these columns. */
#define X2 288u
#define W2 ((O2N_PM_RW - X2) / 2u)
#define H2 (O2N_PM_H / 2u)
#define W8 (SRC_W / 8u)
#define H8 (O2N_PM_H / 8u)

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

/* --- blurs --------------------------------------------------------------- */

/* One box blur of radius r over n values `step` apart, edges held, from a to b (not the same memory). Three in a row come
   close to a Gaussian; a fractional radius takes the share of the outermost pair. */
static void box_line(const float *restrict a, float *restrict b, int32_t n, int32_t step, float radius)
{
    const int32_t r = (int32_t)radius;
    const float f = radius - (float)r, norm = 1.0f / (2.0f * radius + 1.0f);
    float sum = 0.0f;
#define AT(i) a[((i) < 0 ? 0 : (i) >= n ? n - 1 : (i)) * step]
    for (int32_t i = -r; i <= r; i++) {
        sum += AT(i);
    }
    for (int32_t i = 0; i < n; i++) {
        b[i * step] = (sum + f * (AT(i - r - 1) + AT(i + r + 1))) * norm;
        sum += AT(i + r + 1) - AT(i - r);
    }
#undef AT
}

/* The same down the columns, n values a row, with one running sum a column. */
static void box_rows(const float *restrict a, float *restrict b, float *restrict sum, int32_t n, int32_t h, float radius)
{
    const int32_t r = (int32_t)radius;
    const float f = radius - (float)r, norm = 1.0f / (2.0f * radius + 1.0f);
#define ROW(i) (a + (size_t)((i) < 0 ? 0 : (i) >= h ? h - 1 : (i)) * (size_t)n)
    memset(sum, 0, (size_t)n * sizeof(float));
    for (int32_t i = -r; i <= r; i++) {
        const float *q = ROW(i);
        for (int32_t x = 0; x < n; x++) {
            sum[x] += q[x];
        }
    }
    for (int32_t y = 0; y < h; y++) {
        const float *e0 = ROW(y - r - 1), *e1 = ROW(y + r + 1), *out = ROW(y - r);
        float *restrict o = b + (size_t)y * (size_t)n;
        for (int32_t x = 0; x < n; x++) {
            o[x] = (sum[x] + f * (e0[x] + e1[x])) * norm;
            sum[x] += e1[x] - out[x];
        }
    }
#undef ROW
}

/* A Gaussian of sigma (in texels of this plane) over w x h texels of 3 interleaved channels; tmp the same size + a row. */
static void blur3(float *p, float *tmp, int32_t w, int32_t h, float sigma)
{
    /* three boxes of width d have the variance (d * d - 1) / 4 */
    float d = 1.0f;
    const float want = 4.0f * sigma * sigma + 1.0f;
    for (int i = 0; i < 24; i++) {
        d = 0.5f * (d + want / d); /* square root, without the library */
    }
    const float r = (d - 1.0f) * 0.5f;
    for (int32_t y = 0; y < h; y++) {
        for (int32_t c = 0; c < 3; c++) {
            float *l = p + (size_t)y * (size_t)w * 3u + c, *t = tmp + (size_t)y * (size_t)w * 3u + c;
            box_line(l, t, w, 3, r);
            box_line(t, l, w, 3, r);
            box_line(l, t, w, 3, r);
        }
    }
    float *sum = tmp + (size_t)w * 3u * (size_t)h;
    box_rows(tmp, p, sum, w * 3, h, r);
    box_rows(p, tmp, sum, w * 3, h, r);
    box_rows(tmp, p, sum, w * 3, h, r);
}

size_t o2n_pm_work_size(void)
{
    /* three half-size planes, four at an eighth; each plane one row longer for blur3's sums; the row buffers */
    return ((size_t)W2 * 3u * (H2 + 1u) * 3u + (size_t)W8 * 3u * (H8 + 1u) * 4u + (size_t)O2N_PM_RW * 3u * 5u) * sizeof(float);
}

/* A linear-gradient mask: 1 up to a, 0 from b on (shares of the width). */
static float fade(float x, float a, float b)
{
    return clampf((b - x) / (b - a), 0.0f, 1.0f);
}

static float dark(float x)
{
    static const float at[6] = {0.0f, 0.24f, 0.35f, 0.42f, 0.48f, 2.0f}, v[6] = {0.64f, 0.58f, 0.30f, 0.08f, 0.0f, 0.0f};
    uint32_t i = 0;
    while (x > at[i + 1]) {
        i++;
    }
    return v[i] + (v[i + 1] - v[i]) * (x - at[i]) / (at[i + 1] - at[i]);
}

static float dark_low(float x)
{
    return x <= 0.28f ? 0.0f : x < 0.40f ? 0.34f * (x - 0.28f) / 0.12f : x < 0.475f ? 0.34f * (0.475f - x) / 0.075f : 0.0f;
}

/* Row y of the picture in a plane 1/s of its size (its first column at column x_0 of the picture): columns from to to, 3
   channels, linear both ways. */
static void plane_row(const float *plane, int32_t w, int32_t h, int32_t s, int32_t x_0, int32_t y, int32_t from, int32_t to,
                      float *restrict line, float *restrict out)
{
    const float inv = 1.0f / (float)s;
    const float v = clampf(((float)y + 0.5f) * inv - 0.5f, 0.0f, (float)(h - 1));
    const int32_t y0 = (int32_t)v, y1 = y0 + 1 < h ? y0 + 1 : y0;
    const float fy = v - (float)y0;
    const float *restrict a = plane + (size_t)y0 * (size_t)w * 3u, *restrict b = plane + (size_t)y1 * (size_t)w * 3u;
    for (int32_t i = 0; i < w * 3; i++) {
        line[i] = a[i] + (b[i] - a[i]) * fy;
    }
    float u = ((float)(from - x_0) + 0.5f) * inv - 0.5f;
    for (int32_t x = from; x < to; x++, u += inv) {
        const float t = clampf(u, 0.0f, (float)(w - 1) - 0.0001f);
        const int32_t i = (int32_t)t;
        const float f = t - (float)i, *l = line + i * 3, *m = i + 1 < w ? l + 3 : l;
        out[x * 3] = l[0] + (m[0] - l[0]) * f;
        out[x * 3 + 1] = l[1] + (m[1] - l[1]) * f;
        out[x * 3 + 2] = l[2] + (m[2] - l[2]) * f;
    }
}

void o2n_pm_back(const uint8_t *pic, uint32_t stride, uint8_t *back, void *work)
{
    const size_t n2 = (size_t)W2 * 3u * (H2 + 1u), n8 = (size_t)W8 * 3u * (H8 + 1u);
    float *p2 = work, *p6 = p2 + n2, *t2 = p6 + n2, *p14 = t2 + n2, *p16 = p14 + n8, *p34 = p16 + n8, *t8 = p34 + n8;
    float *line = t8 + n8, *row = line + O2N_PM_RW * 3u, *got = row + O2N_PM_RW * 3u;
    for (uint32_t y = 0; y < H2; y++) {
        const uint8_t *a = pic + (size_t)(2u * y) * stride + X2 * 4u, *b = a + stride;
        float *o = p2 + (size_t)y * W2 * 3u;
        for (uint32_t x = 0; x < W2; x++, a += 8, b += 8, o += 3) {
            o[0] = (float)(a[0] + a[4] + b[0] + b[4]) * 0.25f;
            o[1] = (float)(a[1] + a[5] + b[1] + b[5]) * 0.25f;
            o[2] = (float)(a[2] + a[6] + b[2] + b[6]) * 0.25f;
        }
    }
    for (uint32_t y = 0; y < H8; y++) {
        uint32_t sum[W8 * 3u];
        memset(sum, 0, sizeof(sum));
        for (uint32_t k = 0; k < 8u; k++) {
            const uint8_t *a = pic + (size_t)(8u * y + k) * stride;
            for (uint32_t x = 0; x < W8; x++, a += 32) {
                sum[x * 3u] += (uint32_t)a[0] + a[4] + a[8] + a[12] + a[16] + a[20] + a[24] + a[28];
                sum[x * 3u + 1u] += (uint32_t)a[1] + a[5] + a[9] + a[13] + a[17] + a[21] + a[25] + a[29];
                sum[x * 3u + 2u] += (uint32_t)a[2] + a[6] + a[10] + a[14] + a[18] + a[22] + a[26] + a[30];
            }
        }
        for (uint32_t i = 0; i < W8 * 3u; i++) {
            p14[(size_t)y * W8 * 3u + i] = (float)sum[i] * (1.0f / 64.0f);
        }
    }
    memcpy(p16, p14, n8 * sizeof(float));
    memcpy(p34, p14, n8 * sizeof(float));
    memcpy(p6, p2, n2 * sizeof(float));
    /* Each of the mock's layers blurs what the ones before it left, so a later one's sigma holds the earlier ones'. The box
       that made the plane and the linear read blur a little themselves. */
    blur3(p2, t2, (int32_t)W2, (int32_t)H2, 0.85f);  /* 2 px */
    blur3(p6, t2, (int32_t)W2, (int32_t)H2, 3.1f);   /* 6 px over 2 */
    blur3(p14, t8, (int32_t)W8, (int32_t)H8, 1.82f); /* 14 px over 6 and 2 */
    blur3(p34, t8, (int32_t)W8, (int32_t)H8, 4.62f); /* 34 px over them */
    blur3(p16, t8, (int32_t)W8, (int32_t)H8, 2.1f);  /* 16 px, the button hints' strip */
    for (uint32_t i = 0; i < W8 * H8; i++) {         /* the widest: saturate(1.25) */
        float *q = p34 + (size_t)i * 3u;
        const float l = 0.213f * q[0] + 0.715f * q[1] + 0.072f * q[2];
        for (uint32_t k = 0; k < 3u; k++) {
            q[k] = clampf(l + (q[k] - l) * 1.25f, 0.0f, 255.0f);
        }
    }
    /* Everything that depends on the column alone. */
    static float m2[O2N_PM_RW], m6[O2N_PM_RW], m14[O2N_PM_RW], m34[O2N_PM_RW], ms[O2N_PM_RW], da[O2N_PM_RW], dl[O2N_PM_RW];
    for (uint32_t x = 0; x < O2N_PM_RW; x++) {
        const float u = ((float)x + 0.5f) / (float)O2N_PM_W;
        m2[x] = fade(u, 0.37f, 0.46f);
        m6[x] = fade(u, 0.34f, 0.44f);
        m14[x] = fade(u, 0.30f, 0.41f);
        m34[x] = fade(u, 0.25f, 0.38f);
        ms[x] = fade(u, 0.445f, 0.475f) * (1.0f - m34[x]); /* left of it the layers have already blurred it more */
        da[x] = dark(u);
        dl[x] = dark_low(u);
    }
    const int32_t from = (int32_t)(0.25f * O2N_PM_W), e2 = (int32_t)(0.46f * O2N_PM_W) + 1, e6 = (int32_t)(0.44f * O2N_PM_W) + 1,
                  e14 = (int32_t)(0.41f * O2N_PM_W) + 1, e34 = (int32_t)(0.38f * O2N_PM_W) + 1;
#define LAYER(plane, w_, h_, s_, x0_, a_, b_, m_)                                                                                  \
    do {                                                                                                                           \
        plane_row(plane, (int32_t)(w_), (int32_t)(h_), s_, x0_, (int32_t)y, a_, b_, line, got);                                    \
        for (int32_t x = (a_); x < (b_); x++) {                                                                                    \
            const float m = (m_);                                                                                                  \
            row[x * 3] += (got[x * 3] - row[x * 3]) * m;                                                                           \
            row[x * 3 + 1] += (got[x * 3 + 1] - row[x * 3 + 1]) * m;                                                               \
            row[x * 3 + 2] += (got[x * 3 + 2] - row[x * 3 + 2]) * m;                                                               \
        }                                                                                                                          \
    } while (0)
    for (uint32_t y = 0; y < O2N_PM_H; y++) {
        const uint8_t *p = pic + (size_t)y * stride;
        uint8_t *o = back + (size_t)y * O2N_PM_RW * 4u;
        for (uint32_t x = (uint32_t)from; x < O2N_PM_RW; x++) {
            row[x * 3u] = (float)p[x * 4u];
            row[x * 3u + 1u] = (float)p[x * 4u + 1u];
            row[x * 3u + 2u] = (float)p[x * 4u + 2u];
        }
        LAYER(p2, W2, H2, 2, (int32_t)X2, from, e2, m2[x]);
        LAYER(p6, W2, H2, 2, (int32_t)X2, from, e6, m6[x]);
        LAYER(p14, W8, H8, 8, 0, from, e14, m14[x]);
        plane_row(p34, (int32_t)W8, (int32_t)H8, 8, 0, (int32_t)y, 0, from, line, row); /* alone left of `from` */
        LAYER(p34, W8, H8, 8, 0, from, e34, m34[x]);
        for (uint32_t x = 0; x < O2N_PM_RW; x++) {
            row[x * 3u] += (12.0f - row[x * 3u]) * da[x];
            row[x * 3u + 1u] += (12.0f - row[x * 3u + 1u]) * da[x];
            row[x * 3u + 2u] += (12.0f - row[x * 3u + 2u]) * da[x];
        }
        /* the strip: the lowest 104 px, full over 55 % of it, then out towards its top; what its blur reads is as dark */
        const float up = ((float)O2N_PM_H - 0.5f - (float)y) / 104.0f;
        const float strip = up >= 1.0f ? 0.0f : up <= 0.55f ? 1.0f : (1.0f - up) / 0.45f;
        if (strip > 0.0f) {
            plane_row(p16, (int32_t)W8, (int32_t)H8, 8, 0, (int32_t)y, from, (int32_t)O2N_PM_RW, line, got);
            for (uint32_t x = (uint32_t)from; x < O2N_PM_RW; x++) {
                const float m = strip * ms[x], d = dl[x] * strip;
                for (uint32_t k = 0; k < 3u; k++) {
                    const float q = got[x * 3u + k] + (12.0f - got[x * 3u + k]) * da[x];
                    float c = row[x * 3u + k];
                    c += (q - c) * m;
                    row[x * 3u + k] = c + (12.0f - c) * d;
                }
            }
        }
        /* A little noise, less than one step of 8 bits: the wide gradients would show bands. */
        uint32_t noise = y * 0x85EBCA77u + 0x27D4EB2Fu;
        for (uint32_t x = 0; x < O2N_PM_RW; x++) {
            noise = noise * 1664525u + 1013904223u;
            const float d = (float)(noise >> 24) * (1.0f / 256.0f);
            const float r = row[x * 3u] + d, g = row[x * 3u + 1u] + d, b = row[x * 3u + 2u] + d;
            o[x * 4u] = (uint8_t)(r < 255.0f ? r : 255.0f);
            o[x * 4u + 1u] = (uint8_t)(g < 255.0f ? g : 255.0f);
            o[x * 4u + 2u] = (uint8_t)(b < 255.0f ? b : 255.0f);
            o[x * 4u + 3u] = 255;
        }
    }
#undef LAYER
}

/* --- text ---------------------------------------------------------------- */

static uint32_t next_char(const char **s)
{
    const uint8_t *p = (const uint8_t *)*s;
    uint32_t c = *p++;
    if (c >= 0xE0u && p[0] && p[1]) {
        c = (c & 15u) << 12 | (uint32_t)(p[0] & 63u) << 6 | (p[1] & 63u);
        p += 2;
    } else if (c >= 0xC0u && p[0]) {
        c = (c & 31u) << 6 | (p[0] & 63u);
        p += 1;
    }
    *s = (const char *)p;
    return c;
}

static int32_t glyph_of(uint32_t c)
{
    for (uint32_t i = 0; i < PMF_COUNT; i++) {
        if (k_pmf_char[i] == c) {
            return (int32_t)i;
        }
    }
    return -1;
}

static int32_t kern_of(int32_t a, int32_t b)
{
    uint32_t lo = 0, hi = sizeof(k_pmf_kern) / sizeof(k_pmf_kern[0]);
    while (lo < hi) {
        const uint32_t m = (lo + hi) / 2u;
        const int32_t k = k_pmf_kern[m][0] * 4096 + k_pmf_kern[m][1], w = a * 4096 + b;
        if (k == w) {
            return k_pmf_kern[m][2];
        }
        if (k < w) {
            lo = m + 1u;
        } else {
            hi = m;
        }
    }
    return 0;
}

float o2n_pm_text_width(const char *s)
{
    int32_t w = 0, prev = -1;
    while (*s) {
        const int32_t g = glyph_of(next_char(&s));
        if (g < 0) {
            continue;
        }
        w += (prev >= 0 ? kern_of(prev, g) : 0) + k_pmf_adv[g];
        prev = g;
    }
    return (float)w / 64.0f;
}

/* s with its left edge at x and its baseline at y, in rgb at alpha, onto RGBA8 w x h. */
static void text(uint8_t *px, uint32_t stride, uint32_t w, uint32_t h, float x, int32_t y, const char *s, const uint8_t rgb[3],
                 float alpha)
{
    int32_t pen = (int32_t)(x * 64.0f + 0.5f), prev = -1;
    const uint32_t al = (uint32_t)(clampf(alpha, 0.0f, 1.0f) * 256.0f + 0.5f);
    while (*s) {
        const int32_t g = glyph_of(next_char(&s));
        if (g < 0) {
            continue;
        }
        pen += prev >= 0 ? kern_of(prev, g) : 0;
        prev = g;
        const int32_t q = (pen * (int32_t)PMF_SUB + 32) >> 6; /* quarters of a pixel */
        const PmfGlyph *p = &k_pmf_glyph[(uint32_t)g * PMF_SUB + ((uint32_t)q & (PMF_SUB - 1u))];
        const int32_t gx = (q >> 2) + p->x, gy = y - (int32_t)PMF_ASCENT + p->y;
        for (uint32_t r = 0; r < p->h; r++) {
            const int32_t oy = gy + (int32_t)r;
            if (oy < 0 || oy >= (int32_t)h) {
                continue;
            }
            for (uint32_t c = 0; c < p->w; c++) {
                const int32_t ox = gx + (int32_t)c;
                const uint32_t a = k_pmf_bits[p->at + r * p->w + c] * al / 255u; /* 0 to 256 */
                if (!a || ox < 0 || ox >= (int32_t)w) {
                    continue;
                }
                uint8_t *d = px + (size_t)oy * stride + (size_t)ox * 4u;
                for (uint32_t k = 0; k < 3u; k++) {
                    d[k] = (uint8_t)((d[k] * (256u - a) + rgb[k] * a + 128u) >> 8);
                }
            }
        }
        pen += k_pmf_adv[g];
    }
}

/* --- the rows ------------------------------------------------------------ */

#define ROW_X 32
#define ROW_W 372
#define ROW_H 50
#define GAP_H 20
#define PAD 20
#define ARROW_PAD 12
static const uint8_t k_ink[3] = {0xF3, 0xF1, 0xEE};

/* White at alpha over a rounded box (a radius of half its height, as the mock's 25 px), cut at `cut` pixels from its left; the
   cut itself is round too, like the mock's slider (a box of its own with the same radius, inside the pill). */
static void pill(uint8_t *px, float x, float y, float w, float h, float cut, float alpha)
{
    const float r = h * 0.5f;
    const int32_t y0 = (int32_t)(y - 1.0f), y1 = (int32_t)(y + h + 2.0f);
    for (int32_t j = y0 < 0 ? 0 : y0; j < y1 && j < (int32_t)O2N_PM_H; j++) {
        const float cy = (float)j + 0.5f - (y + r);
        for (int32_t i = (int32_t)x; i < (int32_t)(x + w + 1.0f); i++) {
            float cov = 1.0f;
            for (int k = 0; k < (cut < w ? 2 : 1); k++) {
                const float bw = k ? cut : w, rr = bw < 2.0f * r ? bw * 0.5f : r; /* CSS shrinks both radii of a narrow box */
                if (bw <= 0.0f) {
                    cov = 0.0f;
                    break;
                }
                const float u = (float)i + 0.5f - x;
                /* the distance to the box with corner radii (rr, r scaled alike): CSS keeps them circular */
                const float ch = h * 0.5f - rr, qx = (u < rr ? rr - u : u > bw - rr ? u - (bw - rr) : 0.0f);
                const float ay = cy < 0.0f ? -cy : cy, qy = ay > ch ? ay - ch : 0.0f;
                float d2 = qx * qx + qy * qy, d = rr > 0.0f ? rr : 1.0f;
                if (d2 <= 0.0f) {
                    d = 0.0f;
                } else {
                    for (int n = 0; n < 6; n++) {
                        d = 0.5f * (d + d2 / d);
                    }
                }
                cov *= clampf(rr - d + 0.5f, 0.0f, 1.0f);
            }
            const uint32_t a = (uint32_t)(cov * alpha * 256.0f + 0.5f);
            if (!a || i < 0 || i >= (int32_t)O2N_PM_RW) {
                continue;
            }
            uint8_t *d = px + ((size_t)j * O2N_PM_RW + (size_t)i) * 4u;
            for (uint32_t k = 0; k < 3u; k++) {
                d[k] = (uint8_t)((d[k] * (256u - a) + 255u * a + 128u) >> 8);
            }
        }
    }
}

/* (sf130) The pages' line: a dim L, the names (the shown one in full ink over a short bar), a dim R. */
#define HEAD_H 44
#define HEAD_GAP 18
#define TAB_GAP 22.0f

static void tabs_draw(uint8_t *out, const O2nPmTabs *t, float top, float shift, float open)
{
    const int32_t base = (int32_t)top + 30;
    float x = (float)(ROW_X + PAD) + shift;
    if (t->sub) { /* (7.32) one page, and the way back */
        text(out, O2N_PM_RW * 4u, O2N_PM_RW, O2N_PM_H, x, base, "\xE2\x80\xB9", k_ink, 0.45f * open);
        text(out, O2N_PM_RW * 4u, O2N_PM_RW, O2N_PM_H, x + o2n_pm_text_width("\xE2\x80\xB9") + ARROW_PAD, base, t->name[0], k_ink, open);
        return;
    }
    text(out, O2N_PM_RW * 4u, O2N_PM_RW, O2N_PM_H, x, base, "L", k_ink, 0.38f * open);
    x += o2n_pm_text_width("L") + TAB_GAP;
    for (uint32_t i = 0; i < t->n; i++) {
        const float w = o2n_pm_text_width(t->name[i]);
        const bool cur = i == t->cur;
        text(out, O2N_PM_RW * 4u, O2N_PM_RW, O2N_PM_H, x, base, t->name[i], k_ink, (cur ? 1.0f : 0.45f) * open);
        if (cur) {
            pill(out, x, (float)base + 9.0f, w, 3.0f, w, 0.55f * open);
        }
        x += w + TAB_GAP;
    }
    text(out, O2N_PM_RW * 4u, O2N_PM_RW, O2N_PM_H, x, base, "R", k_ink, 0.38f * open);
}

void o2n_pm_draw(const uint8_t *pic, uint32_t stride, const uint8_t *back, const O2nPmTabs *tabs, const O2nPmRow *rows,
                 uint32_t n, float sel, float open, float rows_in, bool rows_only, uint8_t *out)
{
    open = clampf(open, 0.0f, 1.0f);
    rows_in = clampf(rows_in, 0.0f, 1.0f);
    const uint32_t a = (uint32_t)(open * 256.0f + 0.5f);
    if (a == 256u) {
        /* over the last picture of the open menu only the rows' box changes */
        const uint32_t x0 = rows_only ? O2N_PM_BOX_X : 0u, x1 = rows_only ? O2N_PM_BOX_X + O2N_PM_BOX_W : O2N_PM_RW;
        for (uint32_t y = 0; y < O2N_PM_H; y++) {
            const size_t at = ((size_t)y * O2N_PM_RW + x0) * 4u;
            memcpy(out + at, back + at, (size_t)(x1 - x0) * 4u);
        }
    } else {
        for (uint32_t y = 0; y < O2N_PM_H; y++) {
            const uint8_t *p = pic + (size_t)y * stride, *b = back + (size_t)y * O2N_PM_RW * 4u;
            uint8_t *o = out + (size_t)y * O2N_PM_RW * 4u;
            for (uint32_t i = 0; i < O2N_PM_RW * 4u; i++) {
                o[i] = (uint8_t)((p[i] * (256u - a) + b[i] * a) >> 8);
            }
        }
        for (uint32_t i = 3; i < O2N_PM_RW * O2N_PM_H * 4u; i += 4u) {
            out[i] = 255;
        }
    }
    if (!n || !a) {
        return;
    }
    n = n > O2N_PM_ROWS_MAX ? O2N_PM_ROWS_MAX : n;
    float top[O2N_PM_ROWS_MAX];
    float h = 0.0f;
    for (uint32_t i = 0; i < n; i++) {
        h += i && rows[i].gap ? GAP_H : 0;
        top[i] = h;
        h += ROW_H;
    }
    /* the rows come in from a little to the left; (sf130) with the pages' line above them, the two are centred together, and
       a new page's rows come in the same way (rows_in) */
    const float head = tabs && tabs->n ? (float)(HEAD_H + HEAD_GAP) : 0.0f;
    /* (sf130) the pages' line keeps its place from page to page: the block is centred as the tallest page's */
    const float tall = head > 0.0f && tabs->rows_max ? (float)(tabs->rows_max * ROW_H + tabs->gaps_max * GAP_H) : h;
    const float top0 = ((float)O2N_PM_H - (tall > h ? tall : h) - head) * 0.5f, y0 = top0 + head;
    const float shift0 = (1.0f - open) * -12.0f;
    if (head > 0.0f) {
        tabs_draw(out, tabs, top0, shift0, open);
    }
    const float shift = shift0 + (1.0f - rows_in) * -14.0f;
    open *= rows_in; /* from here on: the rows' own alpha */
    sel = clampf(sel, 0.0f, (float)(n - 1u));
    const uint32_t s0 = (uint32_t)sel, s1 = s0 + 1u < n ? s0 + 1u : s0;
    const float f = sel - (float)s0, py = y0 + top[s0] + (top[s1] - top[s0]) * f;
    pill(out, ROW_X + shift, py, ROW_W, ROW_H, ROW_W, 0.13f * open);
    for (uint32_t i = 0; i < n; i++) {
        const float far = sel > (float)i ? sel - (float)i : (float)i - sel;
        const float on = clampf(1.0f - far, 0.0f, 1.0f); /* how much this row is the chosen one */
        if (rows[i].slider >= 0.0f && on > 0.0f) {
            pill(out, ROW_X + shift, py, ROW_W, ROW_H, ROW_W * clampf(rows[i].slider, 0.0f, 1.0f), 0.17f * open * on);
        }
    }
    for (uint32_t i = 0; i < n; i++) {
        const float far = sel > (float)i ? sel - (float)i : (float)i - sel;
        const float on = clampf(1.0f - far, 0.0f, 1.0f);
        const int32_t base = (int32_t)(y0 + top[i]) + 32;
        text(out, O2N_PM_RW * 4u, O2N_PM_RW, O2N_PM_H, (float)(ROW_X + PAD) + shift, base, rows[i].label, k_ink,
             (0.82f + 0.18f * on) * open);
        float right = (float)(ROW_X + ROW_W - PAD) + shift;
        const float w = o2n_pm_text_width(rows[i].value);
        const float vdim = rows[i].pending ? 0.55f : 1.0f; /* (sf114) not in effect yet */
        if (rows[i].slider < 0.0f && on > 0.0f) {
            /* the arrows push the value aside as they come in */
            const float ar = o2n_pm_text_width("\xE2\x80\xBA");
            const float vx = right - (ar + ARROW_PAD) * on - w;
            text(out, O2N_PM_RW * 4u, O2N_PM_RW, O2N_PM_H, vx, base, rows[i].value, k_ink, (0.58f + 0.42f * on) * open * vdim);
            if (rows[i].more) {
                text(out, O2N_PM_RW * 4u, O2N_PM_RW, O2N_PM_H, right - ar, base, "\xE2\x80\xBA", k_ink, 0.58f * on * open);
            }
            if (rows[i].less) {
                text(out, O2N_PM_RW * 4u, O2N_PM_RW, O2N_PM_H, vx - ARROW_PAD - o2n_pm_text_width("\xE2\x80\xB9"), base,
                     "\xE2\x80\xB9", k_ink, 0.58f * on * open);
            }
        } else {
            text(out, O2N_PM_RW * 4u, O2N_PM_RW, O2N_PM_H, right - w, base, rows[i].value, k_ink,
                 (0.58f + 0.42f * on) * open * vdim);
        }
    }
}

void o2n_pm_tile(uint8_t *px, uint32_t w, uint32_t h, float x, float y, const char *s)
{
    static const uint8_t white[3] = {255, 255, 255};
    const int32_t base = (int32_t)y + (int32_t)PMF_ASCENT;
    memset(px, 0, (size_t)w * h * 4u);
    text(px, w * 4u, w, h, x, base, s, white, 1.0f); /* on black: the letters' coverage in every channel */
    for (uint32_t j = 0; j < h; j++) {
        for (uint32_t i = 0; i < w; i++) {
            /* the dark edge: the widest coverage within two pixels, fading out */
            uint32_t e = 0;
            for (int32_t dy = -2; dy <= 2; dy++) {
                for (int32_t dx = -2; dx <= 2; dx++) {
                    const int32_t u = (int32_t)i + dx, v = (int32_t)j + dy;
                    if (u >= 0 && v >= 0 && u < (int32_t)w && v < (int32_t)h) {
                        const uint32_t far = (uint32_t)(dx * dx + dy * dy);
                        const uint32_t c = px[((size_t)v * w + (size_t)u) * 4u] * (far <= 1u ? 150u : far <= 2u ? 115u : far <= 4u ? 60u : 25u) / 255u;
                        e = c > e ? c : e;
                    }
                }
            }
            px[((size_t)j * w + i) * 4u + 3u] = (uint8_t)e;
        }
    }
    for (uint32_t i = 0; i < w * h; i++) {
        uint8_t *p = px + (size_t)i * 4u;
        const uint32_t c = p[0], e = p[3];
        p[3] = (uint8_t)(c + (255u - c) * e / 255u);
        for (uint32_t k = 0; k < 3u; k++) {
            p[k] = (uint8_t)(k_ink[k] * c / 255u);
        }
    }
}
