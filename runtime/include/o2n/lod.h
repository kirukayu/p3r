/*
 * P3R fork (sf173), gpu_lod: geometry by the pixels it is drawn into (notes/pixel_geometry).
 *
 * The game brings the triangles of a machine that draws several times our pixels: on Switch 1's 704x396 a plant of 1860 triangles
 * covers 76 samples, and a third of the GPU's frame is spent on triangles smaller than one. shaders.lod next to the shader pack
 * holds thinner index lists for every static mesh of the game, over the mesh's own vertices, each with the largest scale (pixels a
 * unit) up to which its picture cannot be told from the full mesh's (judge.py, drawn and compared on the PC). A draw takes the list
 * with the fewest triangles that is good at its distance.
 *
 * nvn_lod.c knows meshes and lists and keeps the lists a scene needs in a small pool of GPU memory, read from the card by a thread
 * of its own; nvn_dk.c (lod_*) finds out how a draw's objects lie in its view. Everything but the reader runs on the service thread.
 *
 * Passes of one frame that test each other's depth (the prepass and the G-buffer) must draw the same triangles. So a list counts
 * only from the frame after it came in, and only when every variant the mesh's passes need is in (main and depth lists, mirrored
 * or not), and what a mesh was drawn with is only taken note of at the next frame's start.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define O2N_LOD_SUBS 2048u  /* sub-draws of one draw at most */
#define O2N_LOD_INSTS 2048u /* instances of one draw at most */
#define O2N_LOD_FILE "shaders.lod"

/* A piece of a draw: indices and which of the record's instances it is for. */
typedef struct {
    uint64_t ib;
    uint32_t count;
    uint32_t first, insts;
    uint32_t wide;
} O2nLodSub;

/* How an object lies in a pass: clip space w of a local point c is w[0..2] . c + w[3]; px pixels are covered by a local unit at
   w = 1; the four side planes in local units (inside where side . (c, 1) >= 0), with room for what the material moves. */
typedef struct {
    float w[4];
    float px;
    float side[4][4];
} O2nLodEye;

enum {
    O2N_LOD_SHADOW = 1u, /* a shadow map's pass: lists judged by their cover alone; no other pass tests this depth */
    O2N_LOD_CULL = 2u,   /* parts outside the side planes may be left out */
    O2N_LOD_MOVES = 4u,  /* the vertex shader moves vertices (wind): no lists that stretch triangles over a flat place */
};

/* What is known of a vertex shader, from its own code (notes/pixel_geometry/vs_table.py). */
enum { O2N_LOD_VS_STATIC = 1, O2N_LOD_VS_PRIMITIVE = 2, O2N_LOD_VS_INSTANCED = 3, O2N_LOD_VS_SKINNED = 4 };
#define O2N_LOD_NO_SLOT 0xFFu
typedef struct {
    uint64_t key;
    uint8_t kind;  /* STATIC: the object's rows in the engine's scene buffer (storage buffer 0), its number an attribute per
                      instance; PRIMITIVE: in its own uniform buffer; INSTANCED: that and an instance's own rows in texel buffers;
                      SKINNED: that and the bones' rows in a texel buffer, three texels a bone */
    uint8_t moves; /* 0: nothing but those rows and the view places its vertices; 1: wind and the like; 2: a texture as well */
    uint8_t id;    /* STATIC: that attribute */
    uint8_t view, pass, prim, inst; /* uniform slots: the View, a shadow map's pass, the primitive, the instancing buffer */
    uint8_t texel;                  /* the texture bindings, INSTANCED: of the origins (bits 0-3) and the transforms (4-7);
                                       SKINNED: of the bones (0-3) */
} O2nLodVs;

/* Why a draw of a known mesh went out as the game's (o2n_lod_why). */
enum {
    O2N_LOD_NEAR,    /* the full lists are the right ones at this distance */
    O2N_LOD_NEW,     /* the mesh or one of its passes was first seen this frame */
    O2N_LOD_COMING,  /* the list is on its way or there is no room for it */
    O2N_LOD_ODD,     /* one of its passes draws a list the pack does not know */
    O2N_LOD_WHYS
};

typedef struct O2nLodUse O2nLodUse;

typedef struct {
    uint32_t meshes, mesh_bytes;           /* meshes whose tables are in memory */
    uint32_t lists, list_bytes, pool;      /* lists in the pool, its size */
    uint32_t asked, read, evicted, noroom; /* since the last o2n_lod_stats */
    uint32_t read_kib, read_ms;
    uint32_t uses_new, stale, unknown, odd, bad;
} O2nLodStats;

/* The pack's head and key table; the reader thread. false: no pack or an unsound one (said in the log). */
bool o2n_lod_open(const char *path);
uint32_t o2n_lod_meshes(void); /* how many meshes the pack knows, 0: none is open */
/* The pool: made by the caller at the first need; o2n_lod_pool(NULL, 0, 0) drops everything in it (the device is gone). */
bool o2n_lod_wants_pool(void);
void o2n_lod_pool(void *cpu, uint64_t gpu, uint32_t bytes);

/* Before anything else for a frame: what the reader brought in becomes usable. */
void o2n_lod_frame(uint32_t present);

const O2nLodVs *o2n_lod_vs(uint64_t key); /* NULL: a vertex shader draws go out through as the game has them */
/* The processor's address of a range of the game's GPU memory, NULL: it has none. */
typedef const uint8_t *(*O2nLodCpu)(uint64_t gpu, uint64_t bytes);
/* The mesh and list of an indexed draw of triangles, NULL: none of the pack's, or not known yet. The index list and the positions
   (12 bytes a vertex; vb_size may hold more than the mesh's) are looked at through cpu when the pair is new, and a value of them now and then. view: not a shadow map's pass. */
O2nLodUse *o2n_lod_find(uint64_t ib, uint32_t count, uint32_t wide, uint64_t vb, uint32_t vb_size, O2nLodCpu cpu, bool view);
/* The mesh's place in the pack, for caches of the caller's; the sphere around it. */
uint32_t o2n_lod_mesh(const O2nLodUse *u);
void o2n_lod_ball(const O2nLodUse *u, float centre[3], float *radius);
/* How many parts of the mesh this draw is of: of one part nothing is ever left out (the game has looked at the whole object). */
uint32_t o2n_lod_parts(const O2nLodUse *u);
/* A mesh with bones: the bone (its number in the section's own list) that carries the middle of what this draw is of. */
uint32_t o2n_lod_bone(const O2nLodUse *u);
/* Its material moves it by pictures (the crowd's animations): the lists were judged in those poses, the boxes hold them all. */
bool o2n_lod_posed(const O2nLodUse *u);
/* (7.32) A mesh with bones all of which goes with one of them (but for parts whose boxes say they are everywhere): its parts may be left out for where they are. */
bool o2n_lod_stiff(const O2nLodUse *u);
/* The box round all of a draw's parts, in the mesh: middle and half sizes. */
void o2n_lod_box(const O2nLodUse *u, float c[3], float h[3]);
/* This draw goes out as the game's though its mesh is known: so must the mesh's other draws of the view. false: that was known. */
bool o2n_lod_ban(O2nLodUse *u);
/* A list counts as thinner only if it saves so many triangles of its part (a draw cut in pieces for less costs more than it saves). */
extern volatile uint32_t g_o2n_lod_least;

/* The pieces for `insts` instances from `first` on that all lie as `eye` says, appended to sub[*n]. Returns 1 when they are not just
   the game's own list, 0 when they are, -1 when there is no room for them. quality: pixels a unit are divided by it (1: as judged). */
int o2n_lod_add(O2nLodUse *u, const O2nLodEye *eye, uint32_t flags, float quality, uint32_t first, uint32_t insts, O2nLodSub *sub, uint32_t *n);
/* The same for a draw of many instances, each with its own scale: pixels a unit at its nearest point, below 0 out of view. Runs of
   neighbours with one list are one piece. worth: how many triangles more are cheaper than another draw. */
int o2n_lod_runs(O2nLodUse *u, const float *scale, uint32_t insts, uint32_t flags, float quality, uint32_t worth, uint32_t first, O2nLodSub *sub,
                 uint32_t *n);
/* What the last o2n_lod_add or o2n_lod_runs of a use found, O2N_LOD_NEAR and on. */
uint32_t o2n_lod_why(void);

void o2n_lod_stats(O2nLodStats *s);

#ifdef O2N_LOD_HARNESS
void o2n_lod_reader_step(void); /* the harness has no thread: everything asked for is read now */
#endif
