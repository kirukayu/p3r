/* ownlean.h (P3R fork, sf346): gpu_own_lean, the arithmetic behind the short modules of the runtime's own passes.
 *
 * The upscaler's two passes, the four of a picture ahead of time and the record of the world behind people were gone through instruction by instruction (notes/upscaler/own). What is the same for a
 * whole picture comes out of their uniform blocks now. It is worked out here, and every step is rounded where the old shader rounded it: a bit off in here is a bit off in the picture. The upscaler's passes
 * and the last one of a picture ahead of time have no clamps to the view any more: they draw the picture without its rim, where no clamp does anything. Whether that is so with a frame's own numbers is asked
 * here of the outermost pixels; in between a place only goes one way.
 *
 * Nothing of libnx, deko3d or NVN: the PC's test (notes/upscaler/own/check) compiles this very text. */
#ifndef O2N_OWNLEAN_H
#define O2N_OWNLEAN_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* Of the engine's View buffer, as the passes read it: VIEW[129].xy the view's first texel; [130] its size and 1 / that; [132] the size of the scene's textures and 1 / that; [152].zw the jitter. */
enum { OV_X, OV_Y, OV_W, OV_H, OV_1W, OV_1H, OV_TW, OV_TH, OV_1TW, OV_1TH, OV_JX, OV_JY, OV_N };
#define OV_FROM 129u /* the first of the rows ow_view reads, and how many */
#define OV_ROWS 24u

/* rows: VIEW[129] on. */
static inline void ow_view(float v[OV_N], const float *rows)
{
    memcpy(v + OV_X, rows, 2u * sizeof(float));
    memcpy(v + OV_W, rows + 4, 4u * sizeof(float));
    memcpy(v + OV_TW, rows + 12, 4u * sizeof(float));
    memcpy(v + OV_JX, rows + 23 * 4 + 2, 2u * sizeof(float));
}

typedef struct {
    uint32_t x, y, w, h;
} OwRect;

/* A picture of w x h in five parts that share no pixel: its rim of m pixels, four strips, and last what is left. vw x vh: the view in it (the upscaler's first pass draws a column and a row more); the rim is counted
   from its edge. What is left begins and ends at even places: whole groups of four pixels. False: hardly anything would be left. */
static inline bool ow_five(OwRect r[5], uint32_t w, uint32_t h, uint32_t vw, uint32_t vh, uint32_t m)
{
    if (!m || (m & 1u) || vw > w || vh > h || vw < 2u * m + 64u || vh < 2u * m + 64u) {
        return false;
    }
    const uint32_t x1 = (vw - m) & ~1u, y1 = (vh - m) & ~1u;
    const OwRect k[5] = {{0, 0, w, m}, {0, y1, w, h - y1}, {0, m, m, y1 - m}, {x1, m, w - x1, y1 - m}, {m, m, x1 - m, y1 - m}};
    memcpy(r, k, sizeof(k));
    return true;
}

/* The upscaler's second pass: block Fast, floats 20 to 35 (pass2_lean.glsl K0 to K3). */
static inline void ow_fast2(float k[16], uint32_t out_w, uint32_t out_h)
{
    const float w = 1.0f / (float)out_w, h = 1.0f / (float)out_h;
    const float n[16] = {0.008f,      0.99f,                   0.5f * w, 0.5f * h, 2.5f * w, 2.5f * h, 0.04f, 0.02f,
                         0.00583715f, (float)(-0.5 / 1023.0), 0.3333f,  -0.3333f, 0.9f,     1.0f,     -0.6f, 0.0f};
    memcpy(k, n, sizeof(n));
}

/* The first: floats 36 to 51 (pass1_lean.glsl Q0 to Q3). share: Fast's SHARE.xy as it stands in the block. */
static inline void ow_fast1(float q[16], const float v[OV_N], float share_x, float share_y, uint32_t out_w, uint32_t out_h)
{
    const float sx = v[OV_1W] * (float)out_w * 0.03125f, sy = v[OV_1H] * (float)out_h * 0.03125f; /* a texel to tiles of 32 output pixels */
    const float x0 = -5.0f - v[OV_JX], y0 = -5.0f - v[OV_JY], x1 = 5.0f - v[OV_JX], y1 = 5.0f - v[OV_JY];
    const float n[16] = {0.5f * v[OV_1TW], 0.5f * v[OV_1TH], 0.5f * share_x, 0.5f * share_y, sx,    sy,     4.00801611f, -2.00397754f,
                         x0 * sx,          y0 * sy,          x1 * sx,        y1 * sy,        0.04f, -0.75f, 1.75f,       6.103515625e-05f};
    memcpy(q, n, sizeof(n));
}

/* A picture ahead of time: its block's floats 60 to 67 (fga_common_lean.glsl L0, L1). */
static inline void ow_made(float l[8], uint32_t out_w, uint32_t out_h)
{
    const float w = 1.0f / (float)out_w, h = 1.0f / (float)out_h;
    const float n[8] = {0.004f, 0.0f, 0.5f * w, 0.5f * h, 2.5f * w, 2.5f * h, 0.0f, 0.0f};
    memcpy(l, n, sizeof(n));
}

/* The world behind people: its block's floats 36 to 39 (plate_common_lean.glsl HALF). */
static inline void ow_plate_half(float n[4], uint32_t w, uint32_t h)
{
    n[0] = n[1] = 0.0f;
    n[2] = 0.5f * (1.0f / (float)w);
    n[3] = 0.5f * (1.0f / (float)h);
}

/* Is the first pass, in r, nowhere held at the view's edge (pass1.glsl: min(max(fc, 1.5), VIEW[130].xy - 1.5) + VIEW[129].xy), and is the view what the caller takes it for, in textures of one size (col_w x col_h: the
   colour's; its neighbours were asked for by a texel's step of its own, now by one of the scene's)? */
static inline bool ow_free1(const OwRect *r, const float v[OV_N], uint32_t in_w, uint32_t in_h, uint32_t col_w, uint32_t col_h)
{
    return v[OV_X] == 0.0f && v[OV_Y] == 0.0f && v[OV_W] == (float)in_w && v[OV_H] == (float)in_h && v[OV_TW] == (float)col_w && v[OV_TH] == (float)col_h && r->x >= 1u && r->y >= 1u &&
           (float)(r->x + r->w) - 0.5f <= v[OV_W] - 1.5f && (float)(r->y + r->h) - 0.5f <= v[OV_H] - 1.5f;
}

/* And the second (pass2_calm.glsl): its place in the view, o = fma(fc, INPUT.xy, VIEW[152].zw), within [1, COLOUR.xy], and in the map of what is calm within [0.5 / 99, 98.5 / 99]. input, colour: INPUT.xy and COLOUR.xy as they stand in the block. */
static inline bool ow_free2(const OwRect *r, const float v[OV_N], const float input[2], const float colour[2], uint32_t out_h)
{
    const float x0 = (float)r->x + 0.5f, x1 = (float)(r->x + r->w) - 0.5f, y0 = (float)r->y + 0.5f, y1 = (float)(r->y + r->h) - 0.5f, h = 1.0f / (float)out_h;
    return input[0] > 0.0f && input[1] > 0.0f && __builtin_fmaf(x0, input[0], v[OV_JX]) >= 1.0f && __builtin_fmaf(x1, input[0], v[OV_JX]) <= colour[0] &&
           __builtin_fmaf(y0, input[1], v[OV_JY]) >= 1.0f && __builtin_fmaf(y1, input[1], v[OV_JY]) <= colour[1] && y0 * h >= 0.0050506f && y1 * h <= 0.9949494f;
}

/* And a picture ahead of time's last (fga_out.glsl): min(fc * SCALE.xy, REST.xy). */
static inline bool ow_free3(const OwRect *r, const float scale[2], const float rest[2])
{
    return ((float)(r->x + r->w) - 0.5f) * scale[0] <= rest[0] && ((float)(r->y + r->h) - 0.5f) * scale[1] <= rest[1];
}

/* The pass that asks where four cells agree takes the largest and the smallest of four PAIRS of numbers from the texture unit, which until now gave the largest of single numbers alone. Eight by eight cells whose
   answer is known show at the start whether it does: half floats, two a cell (0x2000: 2^-7, 5 and 2.8 pixels of 1280 x 720 apart from nothing; 0x1000: 2^-11, less than one; 0xc500, 0x4480: -5 and 4.5, marks). */
#define OW_ASK 8u
static inline void ow_ask_cells(uint16_t c[OW_ASK * OW_ASK * 2u])
{
    static const uint16_t k[7][4] = {{1, 1, 0x2000, 0}, {5, 0, 0, 0x2000}, {2, 5, 0xc500, 0}, {5, 3, 0, 0x4480}, {0, 7, 0x1000, 0x1000}, {7, 6, 0, 0xa000}, {5, 6, 0xa000, 0x1000}}; /* x, y, the pair */
    for (uint32_t i = 0; i < OW_ASK * OW_ASK; i++) {
        c[2u * i] = 0x3000;      /* all else goes one way: 0.125, -0.0625 */
        c[2u * i + 1u] = 0xac00;
    }
    for (uint32_t i = 0; i < 7u; i++) {
        const uint32_t at = 2u * (k[i][1] * OW_ASK + k[i][0]);
        c[at] = k[i][2];
        c[at + 1u] = k[i][3];
    }
}

static inline float ow_half(uint16_t h)
{
    const uint32_t e = h >> 10 & 31u, m = h & 1023u, b = e ? (e + 112u) << 23 | m << 13 : 0u; /* (none of them denormal) */
    float f;
    memcpy(&f, &b, sizeof(f));
    return h & 0x8000u ? -f : f;
}

/* Bit y * 8 + x: whether the cells (x, y) to (x + 1, y + 1), the view's last ones taken twice, go one way (fga_even.glsl, for a picture of 1280 x 720 and a view of all eight). */
static inline uint64_t ow_ask_answer(const uint16_t c[OW_ASK * OW_ASK * 2u])
{
    uint64_t a = 0;
    for (uint32_t y = 0; y < OW_ASK; y++) {
        for (uint32_t x = 0; x < OW_ASK; x++) {
            const uint32_t x0 = x < OW_ASK - 2u ? x : OW_ASK - 2u, y0 = y < OW_ASK - 2u ? y : OW_ASK - 2u;
            bool one = true;
            for (uint32_t n = 0; n < 2u; n++) {
                float hi = -1e9f, lo = 1e9f;
                for (uint32_t i = 0; i < 4u; i++) {
                    const float f = ow_half(c[2u * ((y0 + (i >> 1)) * OW_ASK + x0 + (i & 1u)) + n]);
                    hi = f > hi ? f : hi;
                    lo = f < lo ? f : lo;
                }
                one = one && hi < 4.0f && lo > -4.0f && (hi - lo) * (n ? 720.0f : 1280.0f) * 0.5f <= 1.0f;
            }
            a |= (uint64_t)one << (y * OW_ASK + x);
        }
    }
    return a;
}

#endif
