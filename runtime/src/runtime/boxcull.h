/*
 * Draws of unmoving vertices (no bones, no wind) that cannot pass a sample are not sent or not drawn.
 *
 * A mesh section (an index range over a vertex buffer) gets up to four boxes, made once from the game's own memory; every triangle lies in
 * one of them. Two things are done with them:
 *
 *   ASK   The G-buffer's draws that passed nothing in the last frame known: their boxes go out in one batch behind the depth prepass, drawn
 *         with the game's own rows of the object (the scene buffer, read by box_static_vs.glsl on the GPU), each draw's boxes between two
 *         reports of the samples passed. A box without a sample has nothing in it that could pass one, so the draw goes out under a render
 *         condition on that pair. Whatever changed since the last frame, the answer is this frame's.
 *   TEST  A draw whose rows the processor knows for certain, against its pass's side planes: every box beyond one of them, it is not sent.
 *         boxcull_scatter keeps the rows of the scene buffer that the game sends to the GPU, for they are not to be read back in time.
 *
 * C11, no allocation, no threads, nothing of libnx: everything is called from one thread (the service thread) and the caller gives the
 * memory. README.md says how it is called and what the caller has to make sure of.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The processor's address of a range of the game's GPU memory, NULL: it has none, or the GPU has yet to write it (skin_cpu fits). */
typedef const uint8_t *(*BoxCullCpu)(uint64_t gpu, uint64_t bytes);

typedef struct {
    uint64_t ib;     /* the first index */
    uint32_t count;  /* indices, a list of triangles */
    uint32_t wide;   /* 0: 16 bit, 1: 32 bit */
    int32_t base_vertex;
    uint32_t vb_size; /* bytes from vb on */
    uint64_t vb;      /* positions: three floats, 12 bytes a vertex */
} BoxCullGeom;

#define BOXCULL_BOXES 4u   /* of a section */
#define BOXCULL_IDS 8u     /* instances of a draw at most */
#define BOXCULL_ASKS 192u  /* of a frame at most */
#define BOXCULL_INSTS 768u /* boxes of a frame at most: 24 KiB */
#define BOXCULL_NONE 0xFFFFFFFFu

/* One instance of the box draw: two vertex attributes, one step an instance. */
typedef struct {
    float c[3];  /* the middle, in the object */
    uint32_t id; /* the object's number in the scene buffer */
    float h[3];  /* half sizes */
    uint32_t zero;
} BoxCullInst;
typedef struct {
    uint32_t first, count; /* instances; ask k lies between the reports k and k + 1 */
} BoxCullAsk;

/* A pass's four side planes. */
typedef struct {
    float m[4][4]; /* [world x, y, z, 1][plane] */
    float a[4][4]; /* the same with every term's size, for the rounding */
    float move[3];
    bool ok;
} BoxCullPass;

typedef struct {
    uint32_t draws, known;          /* ASK: draws offered; of a section with boxes */
    uint32_t asks, insts, used;     /* asked, their boxes; draws that went out under an answer */
    uint32_t hid, passed, wasted;   /* answers read: all boxes hidden; not; not and the draw was empty all the same */
    uint32_t tested, out;           /* TEST */
    uint32_t norow;                 /* no certain rows for the object */
    uint32_t built, build_bytes, stale, never, full; /* sections boxed, bytes read, changed in memory, not to be boxed, no place in a table */
    uint32_t sections, live;        /* now: sections with boxes, draws that passed nothing lately */
} BoxCullStats;

typedef struct BoxCull BoxCull;

/* Memory: once, 64-byte aligned, ordinary cached memory. */
size_t boxcull_size(void);
BoxCull *boxcull_init(void *mem, BoxCullCpu cpu);
/* Everything known is forgotten (the device or the game's memory is gone). */
void boxcull_reset(BoxCull *s);

/* Before a frame's first draw. present: goes up by one a frame. budget: bytes of the game's memory that may be read for new sections. */
void boxcull_frame(BoxCull *s, uint32_t present, uint32_t budget);

/* ---- ASK ---- */
/* Behind the prepass, once a frame: the boxes to draw. inst has room for BOXCULL_INSTS (it may be write-combined memory: it is only written,
   in order), ask for BOXCULL_ASKS. Returns the asks. */
uint32_t boxcull_batch(BoxCull *s, BoxCullInst *inst, BoxCullAsk *ask);
/* A G-buffer draw that the caller found fit (README.md). key: 64 bits over its index list, count and its objects' numbers (ck_key's). *ask: the
   ask of this frame's batch whose answer holds for it, BOXCULL_NONE: none. Returns what boxcull_answer takes for it, BOXCULL_NONE: nothing
   to tell, BOXCULL_NEW: not known yet, then boxcull_add with the objects' numbers. */
#define BOXCULL_NEW 0xFFFFFFFEu
uint32_t boxcull_draw(BoxCull *s, uint64_t key, const BoxCullGeom *g, uint32_t *ask);
uint32_t boxcull_add(BoxCull *s, uint64_t key, const BoxCullGeom *g, const uint32_t *ids, uint32_t n);
/* Some frames later, when the reports are there: what the draw passed (its own pair of reports: empty), and what the boxes said (-1: it was
   not asked about, 0: hidden, 1: not). */
void boxcull_answer(BoxCull *s, uint32_t draw, bool empty, int boxes);

/* ---- TEST ---- */
/* The rows of the scene buffer. scene: its address; another one than before: all rows are forgotten. */
void boxcull_scene(BoxCull *s, uint64_t scene, uint32_t size);
/* The engine's upload into it (compute shader b9363f8b98d7e3ca), when it is replayed: rows of 16 bytes an element (37), elements, the
   addresses of their numbers (32 bit) and of their rows. */
void boxcull_scatter(BoxCull *s, uint32_t rows, uint32_t n, uint64_t ids, uint64_t data);
/* An object's first four rows as the GPU will see them, NULL: not certain. */
const float *boxcull_rows(BoxCull *s, uint32_t id);
/* As skincull_pass: the columns of clip x, y and w, the move, the viewport, the clamp word of a shadow map's pass. */
bool boxcull_pass(BoxCullPass *p, const float x[4], const float y[4], const float w[4], const float move[3], float vw, float vh, float clamp);
/* true: all of the section's boxes, moved by the rows m, lie beyond a side plane each. The section is made known if it is not. */
bool boxcull_out(BoxCull *s, const BoxCullPass *p, const BoxCullGeom *g, const float m[16]);

/* The boxes of a section, 0: none yet (tests). */
uint32_t boxcull_boxes(BoxCull *s, const BoxCullGeom *g, float out[BOXCULL_BOXES][6]);
/* Counts since the last call. */
void boxcull_stats(BoxCull *s, BoxCullStats *out);
