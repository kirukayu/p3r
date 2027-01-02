/*
 * Skinned draws that lie wholly outside the picture (or a shadow map) are not sent.
 *
 * A vertex with bones is a weighted mean of the places its bones give it. So if, for every bone a draw uses, the box round the
 * vertices that bone moves lies beyond one and the same side plane of the view, no vertex is on the inner side of that plane and the
 * draw cannot make a sample. The boxes are worked out once a mesh, from the game's own index list, positions and bone numbers; a draw
 * then costs its bones' matrices and some forty vector instructions a bone. A draw that is in the picture is let through after the
 * one to four bones that said so the last time.
 *
 * C11, no allocation, no threads, nothing of libnx: everything is called from one thread (the service thread) and the caller gives
 * the memory. README.md says how it is called and what the caller has to make sure of.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The processor's address of a range of the game's GPU memory, NULL: it has none (O2nLodCpu's shape: fold_cpu fits). */
typedef const uint8_t *(*SkinCullCpu)(uint64_t gpu, uint64_t bytes);

/* A pass: its four side planes. Filled by skincull_pass, by value: keep one beside each LodPass. */
typedef struct {
    float m[4][4];  /* [world x, y, z, 1][plane]: a moved world place is inside a plane where the sum is not below 0 */
    float a[4][4];  /* the same with every term's size, for the rounding */
    float move[3];  /* what the shader adds to a world place (View[70]) */
    uint32_t serial; /* 0: not sound, every draw goes out */
    uint32_t kind;   /* 0..3; 3: skincull_parts keeps no answer for it */
} SkinCullPass;

/* A draw's geometry, as the game has it. */
typedef struct {
    uint64_t ib;         /* the first index */
    uint32_t count;      /* indices */
    uint32_t wide;       /* 0: 16 bit, 1: 32 bit */
    int32_t base_vertex;
    uint32_t vb_size;    /* bytes from vb on */
    uint64_t vb;         /* positions: three floats, 12 bytes a vertex */
    uint64_t sk;         /* four bone numbers (bytes), four weights (bytes over 255): 8 bytes a vertex */
    uint32_t sk_size;
} SkinCullGeom;

enum { SKINCULL_DRAW = 0, SKINCULL_OUT = 1 };

typedef struct {
    uint32_t asked;     /* tests */
    uint32_t out;       /* draws answered with OUT */
    uint32_t hinted;    /* let through by the last time's bones alone */
    uint32_t scanned;   /* had to look at more of their bones */
    uint32_t bones;     /* bones tested */
    uint32_t bytes;     /* bytes of the game's memory read by tests (bones, primitives, looks) */
    uint32_t wait;      /* let through: the mesh's boxes are not made yet */
    uint32_t never;     /* let through: a mesh that cannot be boxed */
    uint32_t rest;      /* let through without a test: none of its mesh's draws was outside for a while, three presents of four */
    uint32_t held;      /* let through: too many meshes to look at again in this frame */
    uint32_t odd;       /* let through: no address for the bones or the primitive, or too few bones */
    uint32_t built, build_bytes, stale; /* meshes boxed, bytes read for it, meshes whose memory held something else */
    uint32_t meshes, boxes;             /* now */
} SkinCullStats;

typedef struct SkinCull SkinCull;

/* Memory: once, 64-byte aligned, ordinary cached memory. */
size_t skincull_size(void);
SkinCull *skincull_init(void *mem, SkinCullCpu cpu);
/* Everything known is forgotten (the device or the game's memory is gone). */
void skincull_reset(SkinCull *s);

/* Before a frame's first draw. present: any number that goes up by one a frame. budget: bytes of the game's memory that may be read for
   new meshes in this frame (one piece of 4 KiB more at most); 0: none are made. */
void skincull_frame(SkinCull *s, uint32_t present, uint32_t budget);

/* Whether a skinned vertex shader's clip x, y and w come from the bones, the primitive and the pass alone. moves: O2nLodVs's. The velocity
   pass's shaders add to z, for which the table says moves 1, and the side planes know no z: five keys are let in by name (side_vs.py). Seven keys with moves 0 are
   refused by name: they give a place in the world to a geometry shader (the caller must still refuse every draw with one). */
bool skincull_vs(uint64_t key, uint32_t moves);

/* A pass's planes. x, y, w: the columns of its matrix (clip x = x[0..2] . place + x[3]), move: View[70].xyz, vw x vh: the viewport.
   clamp: row 28's x of a shadow map's pass buffer, 0 for a view. kind: 0 for views, 1 to 3 for the shadow maps, any way: which bones to
   ask first is kept for each. false: not sound, every test of it says DRAW. */
bool skincull_pass(SkinCull *s, SkinCullPass *p, const float x[4], const float y[4], const float w[4], const float move[3], float vw, float vh,
                   float clamp, uint32_t kind);

/* prim: the GPU address of the primitive's uniform buffer (its first four rows are read); bones: of the bones' texel buffer, 48 bytes a
   bone; nbones: how many it holds. */
int skincull_test(SkinCull *s, const SkinCullPass *p, const SkinCullGeom *g, uint64_t prim, uint64_t bones, uint32_t nbones);
/* (7.32) Behind skincull_test for the same draw: whether every bone it uses lies where it lay, to the bit. b0, b1: this frame's bones and the last one's. 1: they do; 0: one does not; -1: which ones it uses is not known yet. */
int skincull_stays(SkinCull *s, const SkinCullGeom *g, uint64_t b0, uint64_t b1, uint32_t nbones);

/* Counts since the last call. */
void skincull_stats(SkinCull *s, SkinCullStats *out);

/* ---- (7.32) a large draw, in parts ----
 *
 * The engine takes a mesh or leaves it, by one box. A chain of 1.4 million triangles (the place F150_107) went through the vertex shader whole while none of it was
 * in the picture: 13.5 ms in the view, 8.5 ms in the sun's map. Here the draw's index list is cut into parts of some thousand triangles, each with its own boxes
 * (one a bone, as above; one alone for a mesh without bones), and what comes back are the runs of parts that are not wholly beyond one side plane. A part left out
 * cannot make a sample, for the same reason a whole draw cannot. */
#define SKINCULL_LEAST 3000u  /* fewer indices are not worth the question */
#define SKINCULL_LARGE 24000u /* indices: a smaller draw is not cut */
#define SKINCULL_RUNS 512u

typedef struct {
    uint32_t first, count; /* indices, from the draw's first */
} SkinCullRun;

typedef struct {
    uint32_t asked, wait, never, odd; /* draws asked about; let through whole: no boxes yet, never any, no address for something */
    uint32_t whole, cut, out;         /* answered: all of it, some of it, nothing */
    uint32_t indices, sent;           /* thousands: of the draws with an answer, and of those what goes out */
    uint32_t built, build_kib, stale;
    uint32_t meshes, parts, boxes;    /* now */
    uint32_t again; /* answers given a second time within a frame */
} SkinCullPartStats;

/* Before a frame's first draw, after skincull_frame: budget as there, a piece of up to 100 KiB more at most. */
void skincull_parts_frame(SkinCull *s, uint32_t budget);

/* rows: the object's matrix (16 floats, ordinary memory) where it is not at prim. g.sk 0: the mesh has no bones.
   The number of runs put into run (SKINCULL_RUNS of them have room there; at most `most` come back, the smallest gaps go out as well), 0: nothing of it can be seen,
   -1: the draw as it is. */
int skincull_parts(SkinCull *s, const SkinCullPass *p, const SkinCullGeom *g, const float *rows, uint64_t prim, uint64_t bones, uint32_t nbones, SkinCullRun *run, uint32_t most);

void skincull_part_stats(SkinCull *s, SkinCullPartStats *out);

/* ---- (7.32) for a question to the depth: pieces with boxes round them (hide.h) ---- */
#define SKINCULL_BODY 0xFFFFFFFFu
typedef struct {
    float c[3], h[3]; /* middle, half sizes */
    uint32_t bone;    /* in this bone's space; SKINCULL_BODY: in the object's */
} SkinCullHull;
typedef struct {
    uint32_t first, count; /* indices, from the draw's first */
    uint32_t hull, hulls;  /* its boxes among those given out, all its triangles are in them; none: it goes out unasked */
} SkinCullPiece;

/* After skincull_parts gave runs for the same draw in the same frame: its parts as pieces, near the eye a part each, farther off so many together as `far` times their distance is long. own: the object's matrix (x, y and z axis,
   place), eye: in the world. At most `most` pieces and `room` boxes; *hulls: how many. 0: none to be had. rows: the 48 bytes of each bone, as the boxes number them (valid until the next call of this module); NULL: the mesh has none. */
int skincull_pieces(SkinCull *s, const SkinCullGeom *g, const float own[16], const float eye[3], float far, uint64_t bones, uint32_t nbones, const SkinCullRun *run, uint32_t runs, SkinCullPiece *out, uint32_t most,
                    SkinCullHull *hull, uint32_t room, uint32_t *hulls, const float (**rows)[12]);

/* A draw that skincull_test knows, as one box in the object's space. false: its boxes are not made, or its bones not to be had. */
bool skincull_hull(SkinCull *s, const SkinCullGeom *g, uint64_t bones, uint32_t nbones, SkinCullHull *out);
