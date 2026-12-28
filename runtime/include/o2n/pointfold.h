#pragma once

/*
 * P3R fork: the point fold (nvn_dk.c pf_*, workshop/pointfold.py). UE 4.27's
 * one-pass point light shadow geometry shader (MainOnePassPointLightGS,
 * ShadowDepthVertexShader.usf) multiplies each vertex's world position by
 * the six cube faces' view-projection matrices (rows of the geometry
 * stage's uniform buffer), culls the triangle per face and emits it to
 * layer = face. On the Switch 1 such a geometry shader costs several times
 * the plain draws it stands for (P3R's dorm room: 5.7 ms of a 44 ms frame
 * for the protagonist's shadow from the ceiling lamp). With the fold the
 * draw goes out six times with no geometry stage: a vertex shader made from
 * the game's (workshop/pointfold.py: the geometry shader's per-vertex work added
 * at its end) takes face k's matrix from the support buffer at
 * O2N_PFOLD_OFFSET, the layer register (method 0x573) picks layer k, and
 * the clipper drops what the geometry shader's culling dropped.
 *
 * The table next to the shader pack, O2N_PFOLD_NAME: O2N_PFOLD_MAGIC, u32
 * geometry shader count, u32 pair count, then O2nPfGs[count] sorted by key
 * and O2nPfPair[count] sorted by (vs, gs). The folded vertex shaders are in
 * the fix pack under their own keys (O2nPfPair.fvs).
 */

#include <stdint.h>

#define O2N_PFOLD_NAME "shaders.pointfold"
#define O2N_PFOLD_MAGIC "O2NPTFD1"
#define O2N_PFOLD_MAX 4096u
/* The face's matrix in the support buffer: four vec4 rows (the translator's
   own fields end below 0x600, workshop/pointfold.py FOLD_OFFSET). */
#define O2N_PFOLD_OFFSET 0x800u
#define O2N_PFOLD_FACES 6u

typedef struct {
    uint64_t key;
    uint8_t bank; /* the uniform buffer the matrices are in: game slot + 3 */
    uint8_t row0; /* face k's rows: row0 + 4k .. row0 + 4k + 3 (16 bytes each) */
    uint8_t pad[6];
} O2nPfGs;
_Static_assert(sizeof(O2nPfGs) == 16, "point fold geometry shader entry");

typedef struct {
    uint64_t vs, gs, fvs;
} O2nPfPair;
_Static_assert(sizeof(O2nPfPair) == 24, "point fold pair");
