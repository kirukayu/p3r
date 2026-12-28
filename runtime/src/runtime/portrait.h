/* portrait: gpu_portrait (P3R fork, sf349; notes/lean/faces): what a talking portrait, its shadow and the banner behind the clock are made of, and the pieces they go out in. Portable C over facecut.c: no GPU, no memory of the
   game's, nothing of the replay's; nvn_dk.c (pt_*) reads the bytes and draws. The service thread alone. */
#ifndef PORTRAIT_H
#define PORTRAIT_H
#include "facecut.h"

/* What a pixel shader is, by its key. All five are drawn through one vertex shader, PT_VS, as an upright quad of six indices. */
enum { PT_NONE, PT_SHADOW, PT_FACE, PT_HOLO, PT_LETTERS, PT_PANEL, PT_KINDS };
#define PT_VS 0x49F665FC39D6BCCEull
uint8_t pt_kind(uint64_t ps);

/* What is read of a draw, as the shaders read it. */
#define PT_ROWS 28u
typedef struct {
    uint16_t ix[6];
    float at[4][3];      /* the vertices' places */
    uint16_t uv[4][2];   /* their coordinates in the textures, half floats */
    float obj[4][4];     /* the object's rows in the scene buffer: its three axes and its place */
    uint32_t vf[4];      /* the vertex factory's numbers: [1] how many coordinates a vertex has, [3] the first vertex */
    float clip[4][4];    /* the vertex stage's View, rows 0 to 3, ... */
    float move[4];       /* ... 70 ... */
    float air[4];        /* ... and 182 */
    float fog[5][4];     /* the vertex stage's buffer of the pass, rows 107 to 111 */
    float pass[4];       /* the pixel stage's, row 114 */
    float light[4];      /* the pixel stage's View, row 135 (y: the exposure), ... */
    float time[4];       /* ... and 142 (z: seconds) */
    float m[PT_ROWS][4]; /* the material's rows; 0 where the buffer has none */
} PtDraw;
/* How many of the material's rows a kind needs. */
uint32_t pt_rows(uint32_t kind);

/* The quad on the target: x0, y0, x1, y1. vp: the viewport's x, y, width, height; up: -1 when the target's rows go down (an upper left origin), else 1. False: another shape, turned, or not flat on the screen. */
bool pt_box(const PtDraw *d, const float vp[4], float up, float box[4]);

/* What the numbers of a draw allow. CUT: where the masks say that nothing is, its alpha is 0. ONE: its opacity is exactly 1. LEAN: the terms the short shaders leave out are exactly nothing (its flat textures and ramps are left to test). */
enum { PT_CUT = 1, PT_ONE = 2, PT_LEAN = 4 };
uint32_t pt_words(uint32_t kind, const PtDraw *d);
/* The flat textures the short shaders take for granted: pairs of a binding and its value (1 white, 0 black); how many. The first of a portrait's has a say in its alpha. */
uint32_t pt_flat(uint32_t kind, uint8_t need[2][2]);
/* The row of the colour ramps (k 0: binding 8, 1: binding 9) a portrait reads; -1: between two rows, or none. */
int32_t pt_ramp(const PtDraw *d, uint32_t k);

/* The textures whose cells decide: the pixel shader's binding and what it is there for. */
enum { PT_BASE, PT_MOUTH, PT_EYES, PT_GLOW, PT_SHARD, PT_WAVE, PT_SHEET, PT_WHOLE };
#define PT_TEXTURES 5u
uint32_t pt_textures(uint32_t kind, uint8_t binding[PT_TEXTURES], uint8_t role[PT_TEXTURES]);

/* A texture's cells and the number of its mask (each mask made has its own, for good). no 0: not known, any cell may hold anything. edge: beyond its edge the last texel goes on (1), it comes again (2), or it goes on in another way with
   texels of its own (3: mirrored, or not the same along both axes): only for the banner's last texture, and only where the quad's coordinates stay inside it. */
typedef struct {
    FcMask m;
    uint32_t no;
    uint8_t edge;
} PtMask;

/* Which shaders draw the pieces: the game's own; the short ones for grey ramps (a shadow's and a hologram's: the only ones there are); those for coloured ramps. */
enum { PT_GAME, PT_GREY, PT_RAMP };
#define PT_OWN 0xFFu /* a piece's cls: the game's own shader; else the number of the short one */
uint64_t pt_key(uint64_t ps, uint32_t variant);
uint32_t pt_variants(uint32_t kind, uint32_t lean, uint8_t v[5]);

/* A question: everything the pieces hang on. */
typedef struct {
    uint8_t kind, lean;
    bool cut;                /* else the whole target is one piece */
    bool over;               /* a shadow: the portrait that is drawn next covers it where its base is solid */
    float box[4], obox[4];
    uint32_t w, h;           /* the target */
    PtMask tex[PT_TEXTURES]; /* as pt_textures has them */
    PtMask obase;
    const PtDraw *d;
} PtAsk;
#define PT_MOVES 8u
typedef struct {
    uint64_t h[2];
    uint32_t used;
    int16_t n;                 /* pieces; 0: nothing of it is to be seen; -1: not to be cut */
    uint8_t moves;
    float slack, at[PT_MOVES]; /* what comes along by itself with the time, as the plan has it, and how far off that may be */
    FcRect r[FC_RECTS];        /* cls: which shader (PT_OWN); those of one shader stand together */
} PtPlan;
#define PT_PLANS 32u
typedef struct {
    PtPlan p[PT_PLANS];
    uint32_t turn;
} PtBook;
/* The pieces: from the book while nothing they hang on has changed, else worked out (*made). slack: how far the shards of a hologram and the waves of the banner may come along before their plan is made anew (widths of the texture; 0: every
   time). Good until the next call. */
const PtPlan *pt_plan(PtBook *b, const PtAsk *a, float slack, bool *made);
#endif
