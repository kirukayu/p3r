/* facecut: where a talking portrait and its shadow can be seen, as scissors for the game's own two quads. No GPU, no allocation, no state. */
#ifndef FACECUT_H
#define FACECUT_H
#include <stdbool.h>
#include <stdint.h>
/* A texture's cells of FC_CELL x FC_CELL texels, a byte each, row by row (facemask_fsh.glsl writes them, once for a texture): what is in the cell. */
#define FC_CELL 16u
#define FC_CELLS 128u /* most in a row and in a column: 2048 texels */
enum { FC_ANY = 1, FC_LOW = 2, FC_RIM = 4, FC_R = 8, FC_G = 16, FC_B = 32 }; /* alpha over 0; under 128/255; over 155/255; red, green, blue over 0 */
typedef struct {
    uint32_t w, h; /* texels; w and h multiples of FC_CELL */
    const uint8_t *cell; /* w / 16 bytes a row */
} FcMask;
typedef struct {
    float u, su, v, sv, u1, v1; /* the layer's own coordinates are (uv - (u, v)) * (su, sv); it shows for u <= x < u1, v <= y < v1 */
} FcWindow;
typedef struct {
    float x0, y0, x1, y1; /* the quad, pixels; its texture coordinates go from 0, 0 to 1, 1 */
    uint32_t w, h;        /* the target */
    FcMask base, layer[2];
    FcWindow win[2];
    FcMask glow, shard; /* the hologram's alone (cell NULL: none) */
    float shift[3];     /* how far its shards have come: added to v for red, green, blue */
    float slack;        /* how much further, either way, each of them may go before this plan is wrong (0: not at all; 0.02 lets a plan serve several frames) */
} FcQuad;
/* What a piece needs: bits. A piece of a class can be drawn by the shader of any class that has all of its bits. */
enum { FC_FIG = 1, FC_EDGE = 2, FC_L0 = 4, FC_L1 = 8, FC_GLOW = 16, FC_SHARD = 32, FC_CLASSES = 64 };
typedef struct {
    uint16_t x0, y0, x1, y1;
    uint8_t cls;
} FcRect;
#define FC_RECTS 192u
/* cost[class]: hundredths of a nanosecond a pixel; piece: the price of one more draw, the same units. Returns the pieces, 0: nothing to be seen, -1: not to be cut (as the game has it).
   shadow: the shadow's pieces, without what the portrait `over` covers with alpha 1 (NULL: nothing covers it). They do not overlap, ever. */
int fc_plan(const FcQuad *q, bool shadow, const FcQuad *over, const uint16_t cost[FC_CLASSES], uint32_t piece, FcRect out[FC_RECTS]);
/* Any other quad of the interface whose alpha is a product of sums of textures: a tile can be seen when every group has a term that has one of its bits there.
   A term reads its texture at (x * su + ou, y * sv + ov), x and y the quad's own coordinates from 0 to 1; loose: how far off that may be, in the texture's coordinates (what rounding does to a large time). */
typedef struct {
    FcMask m;
    float su, ou, sv, ov, loose;
    uint8_t bits, group; /* groups 0, 1, 2, ... without a gap */
    bool wrap;
} FcTerm;
int fc_terms(const float box[4], uint32_t w, uint32_t h, const FcTerm *t, uint32_t n, uint16_t cost, uint32_t piece, FcRect out[FC_RECTS]);
#endif
