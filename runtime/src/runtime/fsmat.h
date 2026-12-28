/* fsmat.h (P3R fork, sf307): gpu_fs_mat, what a material's constants make of its pixel shader.
 *
 * The game's materials are a few graphs full of switches made of numbers: a share of a texture that is 0 or 1, a tint that is white, a one-texel texture where a real one could be. Today's shader reads and
 * multiplies them all. shaders.mats (notes/lean/patterns) lists, for a pixel shader, variants with such numbers folded in, each with the numbers it was folded for; the runtime looks at a draw's own
 * constants and textures and takes the first variant whose numbers all stand there, else the game's shader. Every variant gives the same colours to the bit for the draws it is listed for.
 *
 * This file: the table and the choice. Nothing of libnx or NVN. One thread. */
#ifndef O2N_FSMAT_H
#define O2N_FSMAT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FSMAT_VECS 16u /* vec4s of uniform buffers a shader's rows look at */
#define FSMAT_TEXS 8u  /* and textures */

typedef struct {
    uint64_t ps;             /* the game's pixel shader */
    uint32_t row, vec, tex;  /* its first of each below */
    uint16_t slots;          /* the uniform slots its rows look into, a bit each */
    uint8_t nrow, nvec, ntex;
    uint8_t need;            /* all its rows' needs together */
} FsMat;

typedef struct {
    uint64_t key;    /* the variant, a module of the fix pack */
    uint32_t test;   /* its first test */
    uint8_t ntest;
    uint8_t al16;    /* its storage buffers must stand at multiples of 16 */
    uint8_t need;    /* (sf332) FSMAT_NEED_*, all of them */
} FsMatRow;

#define FSMAT_NEED_PLAIN 1u /* the frame's G-buffer holds shading models 0 and 1 alone */
#define FSMAT_NEED_UBO 2u   /* the game's storage buffer of sky constants stands where a uniform buffer may (gpu_fs_ubo) */

typedef struct {
    uint32_t want;   /* the word, exactly; a texture's texel (0xff: of one byte, that byte) */
    uint8_t is_tex;
    uint8_t at;      /* which of the shader's vec4s, or of its textures */
    uint8_t comp;
} FsMatTest;

typedef struct {
    uint16_t vec4;
    uint8_t slot;
} FsMatVec;

typedef struct {
    FsMat *mat;      /* sorted by ps */
    FsMatRow *row;   /* a shader's together, best first */
    FsMatTest *test;
    FsMatVec *vec;
    uint8_t *tex;    /* deko3d texture bindings */
    uint32_t nmat, nrow, ntest, nvec, ntex;
} FsMats;

/* What a draw has, in the order of the shader's vec[] and tex[]; a bit in *_ok for what could be read. */
typedef struct {
    uint32_t v[FSMAT_VECS][4];
    uint32_t x[FSMAT_TEXS];
    uint32_t v_ok, x_ok;
    uint32_t x_byte; /* textures of one byte a texel */
    bool al16;
    uint8_t have;    /* the needs that hold */
} FsMatDraw;

/* A line: <ps> <variant> <1: al16, 2: PLAIN, 4: UBO, added up> <slot.word=0|1|i<n>,...: 0.0, 1.0 or the whole number n> <binding=texel,...>, "-" for none of them; a shader's lines together, best first. False: the text is not sound, and t is left empty. */
bool fsmat_parse(FsMats *t, const char *text, size_t n);
void fsmat_free(FsMats *t);
const FsMat *fsmat_find(const FsMats *t, uint64_t ps);
/* The first row whose tests all hold (an index into t->row), -1 none. */
int32_t fsmat_pick(const FsMats *t, const FsMat *m, const FsMatDraw *d);

#endif
