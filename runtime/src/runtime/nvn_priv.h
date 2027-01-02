#pragma once

/*
 * The NVN layer's shared state: nvn.c (entry points, on game threads) and
 * nvn_dk.c (deko3d, on the graphics service thread).
 *
 * Game threads record commands and keep the in-place records. Everything
 * that needs libnx or IPC (device, queues, memory blocks, fences, the
 * swapchain, image creation, sampler descriptors, shader loading, replay)
 * runs on the service thread, through o2n_gfx_run.
 *
 * Tables are fixed arrays. A slot is 1-based in the game's record (0 = none)
 * and is taken and freed under g_nvn.lock.
 */

#include <deko3d.h>
#include <stdbool.h>
#include <stdint.h>

#include "o2n/gfx.h"
#include "o2n/gsfold.h"
#include "o2n/pointfold.h"
#include "o2n/held.h"
#include "o2n/lod.h" /* P3R fork (sf173) */
#include "o2n/nvn_abi.h"
#include "o2n/nvn_cmd.h" /* IWYU pragma: export */
#include "o2n/pgate.h"
#include "o2n/spanset.h"
#include "o2n/spin.h"
#include "o2n/upscale.h"

/* P3R fork (sf196), gpu_framegen: the most pictures made between two of the game's. */
#define NVN_FG_MADE 2u

/* One title had more than 2048 pools alive at once in a 4-player match. */
#define NVN_MAX_POOLS O2N_NVN_MAX_POOLS
#define NVN_MAX_QUEUES 4
#define NVN_MAX_SYNCS 4096
#define NVN_SQ_NEVER 0x80000000u
#define NVN_MAX_WINDOWS 2
#define NVN_TEX_BLOCK 1024
#define NVN_TEX_BLOCKS 64 /* 65536 textures */
#define NVN_PROG_BLOCK 1024
#define NVN_PROG_BLOCKS 32 /* 32768 programs */

/* RPC deadline for ordinary service-thread work; waits poll in slices. */
#define NVN_RPC_MS 20000u
#define NVN_WAIT_SLICE_NS 2000000ull

/* --- recorded commands (nvn_cmd.h records) -------------------------------- */

enum {
    OP_RENDER_TARGETS = 1,
    OP_VIEWPORTS,
    OP_DEPTH_RANGES,
    OP_SCISSORS,
    OP_CLEAR_COLOR,
    OP_CLEAR_DS,
    OP_PROGRAM,
    OP_UBO,
    OP_SSBO,
    OP_TEXTURE,
    OP_IMAGE,
    OP_VBUF,
    OP_VATTRIB,
    OP_VSTREAM,
    OP_BLEND,
    OP_COLOR,
    OP_CHMASK,
    OP_DEPTH_STENCIL,
    OP_POLYGON,
    OP_MULTISAMPLE,
    OP_TEX_POOL,
    OP_SAMP_POOL,
    OP_DRAW,
    OP_DRAW_IDX,
    OP_DRAW_INDIRECT,
    OP_DRAW_IDX_INDIRECT,
    OP_DISPATCH,
    OP_BARRIER,
    OP_FENCE,
    OP_WAIT,
    OP_COPY_BUF,
    OP_COPY_B2T,
    OP_COPY_T2T,
    OP_PRIM_RESTART,
    OP_PATCH_SIZE,
    OP_POLY_OFFSET,
    OP_STENCIL,
    OP_RAST_DISCARD,
    OP_COUNTER,
    OP_DEPTH_BOUNDS,
    OP_TILED_CACHE, /* nvnCommandBufferSetTiledCacheAction / TileSize */
    OP_UNSUPPORTED, /* a command the replay cannot do: payload names it */
    OP_COPY_T2B,    /* nvnCommandBufferCopyTextureToBuffer */
    OP_STATE,       /* small dynamic state: RecWords, words[0] an ST_* */
    OP_CLEAR_TEX,   /* nvnCommandBufferClearTexture{,i,ui}: RecClearTex */
    OP_DISPATCH_INDIRECT, /* nvnCommandBufferDispatchComputeIndirect: RecBuffer addr */
    OP_UPDATE_UBO,  /* nvnCommandBufferUpdateUniformBuffer: RecUpdateUbo */
    OP_REPORT_VALUE, /* nvnCommandBufferReportValue: RecBuffer (slot = value, addr) */
    OP_RESOLVE,     /* nvnCommandBuffer{,Tiled}Downsample{,TextureView}: RecResolve */
    OP_EVENT,       /* nvnCommandBufferSignalEvent / WaitEvent: RecEvent */
    OP_CLEAR_BUF,   /* nvnCommandBufferClearBuffer: RecClearBuf */
    OP_MULTI_DRAW_COUNT, /* nvnCommandBufferMultiDraw{Arrays,Elements}IndirectCount */
    OP_SEP_TEXTURE, /* nvnCommandBufferBindSeparateTexture(s): RecHandle */
    OP_SEP_SAMPLER, /* nvnCommandBufferBindSeparateSampler(s): RecHandle */
    OP_SRV_SNAP,    /* P3R fork: the bytes of a shader resource view table at its bind: RecSrvSnap */
    OP_UBO_SNAP,    /* P3R fork: a uniform buffer's bytes at its bind (gpu_ubo_snap): RecSrvSnap, stage | slot << 8 */
    OP_COUNT
};

/* gpu_timestamps (O2N_TS_*), for nvnDeviceGetTimestampInNanoseconds. */
uint32_t o2n_nvn_ts_mode(void);

typedef struct {
    uint32_t tex; /* texture slot, 0 none */
    uint32_t reserved;
    NvnView view;
} RecTarget;

typedef struct {
    uint32_t ncolor;
    uint32_t reserved;
    RecTarget depth;
    RecTarget color[8];
} RecRenderTargets;

typedef struct {
    uint32_t first, n;
    float v[];
} RecFloats;

typedef struct {
    uint32_t first, n;
    int32_t v[];
} RecInts;

typedef struct {
    uint32_t index, mask;
    uint32_t rgba[4];
} RecClearColor;

typedef struct {
    float depth;
    uint32_t depth_mask, stencil, stencil_mask;
} RecClearDs;

typedef struct {
    uint32_t prog; /* program slot */
    uint32_t stages;
} RecProgram;

typedef struct {
    uint32_t stage, slot;
    uint64_t addr;
    uint64_t size;
} RecBuffer;

typedef struct {
    uint32_t stage, slot;
    uint64_t handle;
} RecHandle;

typedef struct {
    uint32_t n, reserved;
    uint32_t words[];
} RecWords;

/* OP_UNSUPPORTED words[0]: what the replay cannot do (nvn_dk.c names them). */
enum {
    U_XFB_BEGIN = 1,
    U_XFB_END,
    U_XFB_BIND,
    U_XFB_DRAW,
    U_XFB_PAUSE,
    U_XFB_RESUME,
    U_DRAW_TEXTURE,
    U_SUBROUTINES,
    U_CONDITIONAL,
    U_COUNT
};

/* OP_STATE words[0]; the values follow (floats as their bits). */
enum {
    ST_ALPHA_REF = 1,   /* ref */
    ST_BLEND_COLOR,     /* r, g, b, a */
    ST_LINE_WIDTH,      /* width */
    ST_POINT_SIZE,      /* size */
    ST_SAMPLE_MASK,     /* mask */
    ST_CONSERVATIVE,    /* enable */
    ST_DILATE,          /* conservative raster dilate */
    ST_SUBPIXEL_BIAS,   /* x bits, y bits */
    ST_DEPTH_CLAMP,     /* enable */
    ST_TESS_OUTER,      /* 4 levels */
    ST_TESS_INNER,      /* 2 levels */
    ST_COVERAGE_TABLE,  /* 16 factors */
    ST_VIEWPORT_SWIZZLE, /* first, n, then a word per viewport: x, y, z, w bytes */
    ST_RENDER_ENABLE,   /* enable */
    ST_COMPUTE_ENABLE,  /* enable (NVN2) */
    ST_COPY_ENABLE,     /* enable (NVN2) */
    ST_DISCARD_COLOR,   /* target */
    ST_DISCARD_DS,
    ST_RESOLVE_DEPTH,
    ST_PROVOKING, /* mode: 0 first vertex, 1 last (NVN2) */
    ST_RENDER_COND, /* NVN mode (0 draw while equal, 1 while not), address low, high */
};

typedef struct {
    RecTarget dst;
    NvnCopyRegion r;
    uint32_t mask, reserved;
    uint32_t rgba[4]; /* raw words: floats, or integers for the i/ui variants */
} RecClearTex;

typedef struct {
    uint64_t ubo;
    uint32_t ubo_size, off, size, reserved;
    uint8_t data[];
} RecUpdateUbo;

/* P3R fork (o2n/nvn_pack.h O2N_PACK_SRV_UBO): what a shader resource view
   table held when the game bound it, recorded right after that bind (nvn.c
   srv_snap). The replay reads the tables' buffer addresses and texture
   handles from these bytes, not from the game's memory, which the game has
   used for other data by then. */
#define NVN_SRV_SNAP_MAX 0xC00u
#define NVN_SUB_AT 64u /* (sf314) the ticks at which the game made its last submits on the first queue */
extern uint64_t g_nvn_sub_at[NVN_SUB_AT];
extern uint32_t g_nvn_sub_at_n;
#define NVN_SRV_MEMO 32u /* P3R fork (sf136): shader resource views srv_extents keeps an answer for, per stage */
#define NVN_UBO_SNAP_MAX 0x1800u /* P3R fork: gpu_ubo_snap's largest copy (the View uniform buffer is 0x1690) */
extern uint32_t g_nvn_ubo_snap; /* gpu_ubo_snap: 0 off, 1 check, 2 fix */
typedef struct {
    uint32_t stage, size;
    uint64_t addr; /* the table's GPU address, as the bind record has it */
    uint8_t data[];
} RecSrvSnap;

typedef struct {
    RecTarget src, dst;
} RecResolve;

typedef struct {
    uint64_t gpu;   /* the event's 32-bit value */
    uint32_t wait;  /* 0 signal, 1 wait */
    uint32_t mode;  /* NVNeventSignalMode / NVNeventWaitMode */
    uint32_t loc;   /* NVNeventSignalLocation */
    uint32_t value;
} RecEvent;

typedef struct {
    uint64_t dst, size;
    uint32_t value, reserved;
} RecClearBuf;

typedef struct {
    uint32_t prim, type; /* type: NVNindexType, or ~0u for arrays */
    uint64_t ib, indirect, count;
    uint32_t max, stride;
} RecMultiDraw;

typedef struct {
    uint64_t addr;
    uint32_t n, reserved;
} RecPool;

typedef struct {
    uint32_t prim, first, count, base_instance, instances, reserved;
} RecDraw;

typedef struct {
    uint32_t prim, type, count, base_instance, instances;
    int32_t base_vertex;
    uint64_t ib;
} RecDrawIdx;

typedef struct {
    uint32_t prim, type;
    uint64_t ib, indirect;
} RecDrawIndirect;

typedef struct {
    uint64_t src, dst, size;
    uint32_t flags, reserved;
} RecCopyBuf;

typedef struct {
    uint64_t src;
    int64_t row, image;
    RecTarget dst;
    NvnCopyRegion r;
    uint32_t flags;
} RecCopyB2T;

typedef struct {
    RecTarget src, dst;
    NvnCopyRegion sr, dr;
    uint32_t flags;
    uint32_t mark; /* REC_T2T_*: what made the copy */
} RecCopyT2T;
#define REC_T2T_COPY 0u /* the game's own copy */
#define REC_T2T_DLSS 1u /* the DLSS stand-in's (nvn.c): a runtime upscaler may take it */

typedef struct {
    RecTarget src;
    NvnCopyRegion r;
    uint32_t flags, reserved;
    uint64_t dst;
    int64_t row, image; /* the copy strides in bytes (0: packed) */
} RecCopyT2B;

/* --- host tables ------------------------------------------------------------ */

/* A memory block over part of a pool (service thread makes it; game threads
   read it through the pool's window index once published). The game's pools
   are larger than a Switch 1 has memory (a 3.5 GB one in one game), and the
   GPU needs memory behind every byte it maps, so only the windows that
   textures, buffers and descriptor pools use get mapped. lo and hi are pool
   offsets, multiples of the window (NVN_RANGE_SHIFT) or the pool's end. */
#define NVN_RANGE_SHIFT 21 /* 2 MiB */
/* Shader code pools get no whole-pool block: the game's code never runs, so
   their address only names shaders (o2n_nvn_gpu_to_cpu reads the code
   through the CPU). It lies outside the GPU's 40-bit space, so it never
   aliases real GPU memory, and every address the game is told in such a pool
   (the pool's, its buffers') stays made up, since a shader's code address
   may be one of its buffers'. A Switch 2 title also keeps data there:
   buffers, texture and sampler descriptors, textures, events (Fast Fusion:
   its texture descriptors; the GPU refused the made-up address, seen on
   hardware). That data gets partial blocks, and a made-up address is moved
   to them where it goes to the GPU (nvn.c data_addr). */
#define NVN_SHADER_POOL_GPU(slot) ((1ull << 40) + ((uint64_t)(slot) << 32))
#define NVN_SHADER_POOL_LO NVN_SHADER_POOL_GPU(1)
#define NVN_SHADER_POOL_HI NVN_SHADER_POOL_GPU((uint64_t)NVN_MAX_POOLS + 1)
/* NC_RANGE a[4]: a stand-in block when there is no memory; the partial
   blocks of a shader code pool instead of its made-up address. */
#define NVN_RANGE_STANDIN 1u
#define NVN_RANGE_DATA 2u
typedef struct NvnRange {
    uint64_t lo, hi;
    DkMemBlock mb;
    uint64_t gpu;
    bool image; /* has deko3d's image mappings (textures can use it) */
    struct NvnXImg *ximg; /* else image mappings of the runtime's own, at the first texture */
    bool ahead; /* (sf478) made by the maker thread */
    struct NvnRange *next;
} NvnRange;

/* P3R fork (sf184), bind_fast: by pool slot, for a shader code pool whose one block covers all of it (RANGE_WHOLE): that
   block's GPU address. size is 0 while there is none: it is written last, and taken back before the block goes. The service
   thread writes, any thread reads. */
#define NVN_FLAT 2048u
typedef struct {
    uint64_t size, gpu;
    struct NvnXImg *ximg; /* the runtime's own image mappings over it, once its first texture made them */
    uint64_t pad;
} NvnFlat;
extern NvnFlat g_nvn_flat[NVN_FLAT];

typedef struct {
    uint32_t used;
    uint32_t flags;
    uint8_t *cpu;
    uint64_t size;
    DkMemBlock mb;   /* whole-pool block: made only for nvnMemoryPoolGetBufferAddress */
    uint64_t gpu;
    uint32_t state;  /* 0 no block yet, 1 block (or a shader code pool's address), 2 failed */
    uint32_t serial;
    /* Partial blocks. win[i] is the largest block that covers window i, or
       NULL; ranges lists every block (for teardown). */
    NvnRange *ranges;
    NvnRange **win;
    uint32_t nwin;
    uint32_t nranges;
    uint64_t range_bytes;
    uint64_t win_bytes; /* windows with a block (range_bytes counts overlaps twice) */
    uint64_t *seen;     /* shader code pools: 256-byte units of keyed code (NC_SHADER_SEEN) */
    uint64_t dropped;   /* bytes given back from it with their data (keyed shader code, discard pool) */
    uint64_t gb_bytes;  /* bytes given back when it was made (o2n/giveback.h; service thread) */
    /* Pool offsets that span the levels textures left out (texture_size),
       given back with their data; 0, 0: none (service thread). */
    uint64_t cut_lo, cut_hi;
    uint32_t vpend;     /* virtual pools: runs mapped only at first use (nvn_vpool.c) */
    bool noimage;       /* the whole-pool block has no deko3d image mappings */
    struct NvnXImg *ximg; /* then image mappings of the runtime's own (first texture) */
    uint8_t vraw;       /* virtual pools: an address into it was handed out, so every
                           later run is mapped at once (nvn_vpool.c) */
    bool warned; /* a "no room" error was logged for this pool */
    bool cmdmem; /* the game gave part of it as command memory (game threads set it) */
    /* P3R fork (sf132, gpu_rec_mirror): the runtime's cached mirror of the pool's bytes, where the records of its
       command memory go (nvn.c rec_mirror); made once by the first game thread that gives command memory from the
       pool (mirror_state 0 none, 1 being made, 2 made, 3 refused), freed with the pool. */
    uint8_t *mirror;
    uint32_t mirror_state;
    /* Virtual pools (nvn_vpool.c): the GPU range and its mapped runs, or,
       when the boot self-test found no working page mapping, the physical
       pool this one is aliased onto (alias: its slot; flags then lack
       NVN_POOL_VIRTUAL and cpu is that pool's memory + alias_off). */
    struct NvnVPool *vp;
    uint32_t alias;
    uint64_t alias_off;
    /* (sf478) The block over all of it, made and taken down by a thread of its own while the game's thread waits (nvn_dk.c "the maker
       thread"). pre: NVN_PRE_*; ready, ready_x: what was made, until the service thread takes it, or what is to go. */
    uint32_t pre;
    DkMemBlock ready;
    struct NvnXImg *ready_x;
} NvnPoolHost;
#define NVN_PRE_RING 256u
#define NVN_PRE_LEAST (128ull << 10)
#define NVN_PRE_MOST (32ull << 20) /* nvn_dk.c RANGE_WHOLE */
extern uint32_t g_nvn_pre_ring[NVN_PRE_RING], g_nvn_pre_head, g_nvn_pre_tail;
enum { NVN_PRE_NONE, NVN_PRE_ASKED, NVN_PRE_MAKING, NVN_PRE_DONE, NVN_PRE_DROP, NVN_PRE_DROPPING };
extern volatile uint32_t g_o2n_pre_on, g_o2n_pre_n[8];
extern uint32_t g_nvn_pre_up;      /* the thread is there */
void o2n_nvn_pre_ask(uint32_t slot);  /* a thread of the game's, before it asks the service thread for a texture in that pool: stands until the block is there */
void o2n_nvn_pre_post(uint32_t slot, NvnPoolHost *h, uint32_t what); /* any thread */
void o2n_nvn_pre_gone(NvnPoolHost *h); /* a thread of the game's, behind the pool's end: stands until its block is gone */
/* nvn_vpool.c: image mappings made and taken down without a note, for that thread; and the notes, for the service thread. */
struct NvnXImg *o2n_nvn_ximg_ahead(DkMemBlock mb, uint8_t *cpu, uint64_t size, uint32_t flags);
void o2n_nvn_ximg_taken(struct NvnXImg *x, uint32_t slot);
void o2n_nvn_ximg_going(struct NvnXImg *x);
void o2n_nvn_ximg_drop(struct NvnXImg *x);
bool o2n_nvn_ximg_whole(const struct NvnXImg *x); /* its block-linear mapping is there */

/* What the game puts in its pools (diagnostics: o2n_nvn_mem_status). Index:
   the pool's slot, or 0 for slots from NVN_CENSUS_POOLS on. The texture
   fields up to tex_high are written by the service thread (tex_init), the
   rest by game threads (atomic adds); cumulative, a reused slot adds up. */
#define NVN_CENSUS_POOLS 8
#define NVN_CENSUS_SIDES 6 /* largest side up to 256, 512, 1024, 2048, 4096, more */
typedef struct {
    uint64_t tex, tex_bytes, tex_mipped_bytes, tex_compressible_bytes;
    uint64_t side_bytes[NVN_CENSUS_SIDES];
    uint64_t tex_high; /* highest end offset of a texture's storage */
    uint64_t tex_freed, tex_freed_bytes;
    uint64_t buf, buf_bytes, buf_freed, buf_freed_bytes;
    uint64_t buf_high;
} NvnCensus;
extern NvnCensus g_nvn_census[NVN_CENSUS_POOLS];
/* Diagnostics (frame capture, pass readback, draw dump) and the render
   size stretch: the texture last registered at each texture id and image
   id, in any pool (nvn.c register_tex). Exact by id: a page of
   NVN_REG_PAGE entries is taken for each range of ids the game registers
   in (one title registers its loaded textures at low ids and its frame
   targets in a ring near id 0x1cb00; a table hashed by id lost the low
   ones). A handle's id has 20 bits. 20 bytes an entry: 2.5 MiB for
   textures, 640 KiB for images (96 and 24 pages ran out in two titles,
   and the render size stretch looks its source up here). */
#define NVN_REG_IDS (1u << 20)
#define NVN_REG_PAGE_BITS 8u
#define NVN_REG_PAGE (1u << NVN_REG_PAGE_BITS)
#define NVN_REG_TEX_PAGES 512u /* 131072 texture ids: one title's whole pool (0x20000) */
#define NVN_REG_IMG_PAGES 128u /* 32768 image ids (one title used more than 6144) */
typedef struct {
    uint32_t slot; /* texture slot, 0 none */
    NvnView view;
} NvnRegEntry;
extern NvnRegEntry g_nvn_reg_tex[NVN_REG_TEX_PAGES * NVN_REG_PAGE];
extern NvnRegEntry g_nvn_reg_img[NVN_REG_IMG_PAGES * NVN_REG_PAGE];
/* Each id range's page in the table above, plus one; 0 none. */
extern uint16_t g_nvn_reg_tex_dir[NVN_REG_IDS >> NVN_REG_PAGE_BITS];
extern uint16_t g_nvn_reg_img_dir[NVN_REG_IDS >> NVN_REG_PAGE_BITS];
/* P3R fork (sf154): which texture ids ([0]) and image ids ([1]) are registered to a window texture now, one bit an id:
   gpu_present_direct checks the handles the bindings send against them (nvn_dk.c pd_read_seen) with one load instead
   of a registry look-up (exp295: 0.5 ms of the service thread a frame). Kept where an id is registered (nvn.c
   register_tex: o2n_nvn_winid_set) and, for ids registered before their window was made, by win_init's scan. */
extern uint64_t g_nvn_winid[2][NVN_REG_IDS / 64];
/* Whether texture slot is one of a made window's textures (any thread; a window's textures stay while it lives). */
bool o2n_nvn_slot_is_window(uint32_t slot);
/* Id registered to slot now, 0: to nothing: its bits follow (both: an id is one descriptor, sf161). */
void o2n_nvn_winid_set(uint32_t id, uint32_t slot);
/* One of the two tables' entry at an id (registered as an image, or as a texture), or NULL. */
static inline const NvnRegEntry *nvn_reg_at(bool image, uint32_t id)
{
    if (id >= NVN_REG_IDS) {
        return NULL;
    }
    uint32_t pg = __atomic_load_n(&(image ? g_nvn_reg_img_dir : g_nvn_reg_tex_dir)[id >>
                                                                                  NVN_REG_PAGE_BITS],
                                  __ATOMIC_ACQUIRE);
    if (!pg) {
        return NULL;
    }
    const NvnRegEntry *e = &(image ? g_nvn_reg_img : g_nvn_reg_tex)[(pg - 1) * NVN_REG_PAGE +
                                                                    (id & (NVN_REG_PAGE - 1))];
    return __atomic_load_n(&e->slot, __ATOMIC_ACQUIRE) ? e : NULL;
}
/* P3R fork (sf161): the texture the descriptor at an id names, or NULL. A pool has one descriptor an id, the last one
   registered, whichever call made it: register_tex empties the other table's entry, so at most one of the two holds the id.
   P3R registers its buffers' UAVs with nvnTexturePoolRegisterImage and its textures' UAVs with
   nvnTexturePoolRegisterTexture, out of one list of ids. While an old image registration stayed and went first, the image
   handle of a texture registered later at such an id named a dead buffer (exp301: the TAA's output at id 5488 "8x1" for
   960x540). The TAA's two outputs take turns, so gpu_taau3 ran every other frame and the picture shook until the textures
   were made again. */
static inline const NvnRegEntry *nvn_reg_find(bool image, uint32_t id)
{
    const NvnRegEntry *e = nvn_reg_at(image, id);
    return e ? e : nvn_reg_at(!image, id);
}
/* (sf161) Registrations that took an id over from the other kind so far (nvn.c reg_clear). */
extern uint32_t g_nvn_reg_turned;
/* An image handle's registration. */
static inline const NvnRegEntry *nvn_reg_find_image(uint32_t id)
{
    return nvn_reg_find(true, id);
}
/* Set by the game's first image registration (nvnTexturePoolRegisterImage):
   the frame capture follows the compute work after it. */
extern volatile uint32_t g_nvn_first_image;
/* Tells the replay of the first image registration (any thread, once):
   it then starts that capture or notes it at its next record. */
void o2n_nvn_rx_first_image(void);
/* Game threads' time in service calls (nvn.c rpc), in system ticks, for the
   frame pacing report (nvn_dk.c fp_present): [0] sync polls, queue finishes
   and presents (waits for the GPU or the display), [1] every other call,
   which waits for the service thread; and the longest single call since the
   last present. */
extern uint64_t g_nvn_wait_ticks[2], g_nvn_wait_max;
/* P3R fork: the game's nvnSyncWait calls with no wait (a poll: is the GPU past this sync yet?) and those that found
   it not signalled, for the frame pacing report's occlusion line (nvn.c nvnSyncWait; atomics). UE reads occlusion
   query results only once they are there: a poll that finds them late leaves the objects drawn. */
extern uint64_t g_nvn_sync_polls, g_nvn_sync_polls_late;
/* The largest-textures list (nvn_dk.c top_add): textures of each kind freed
   since the kind took its place, counted by nvnTextureFinalize; a kind's
   generation changes when another kind replaces it. */
#define NVN_TOP_KINDS 64
extern uint32_t g_nvn_top_freed[NVN_TOP_KINDS], g_nvn_top_gen[NVN_TOP_KINDS];
/* P3R fork: live textures by kind (0 sampled only, 1 render target or image: NVN flags 0x8
   compressible or 0x4 image) and largest side (up to 64, 128, 256, 512, 1024, 2048, more):
   counts and bytes. The service thread adds at init, game threads take away at finalize. */
#define NVN_LIVE_SIDES 7
extern uint64_t g_tex_live_n[2][NVN_LIVE_SIDES], g_tex_live_bytes[2][NVN_LIVE_SIDES];
extern uint64_t g_nvn_top_freed_bytes[NVN_TOP_KINDS];

/* Texel calls (nvnTextureWriteTexels / ReadTexels) by call site, texture and
   kind (bit 0 read, bit 1 block-linear: a GPU copy the call waits for; else
   a CPU copy). Game threads add (nvn.c texel_count); the frame pacing summary
   lists the busiest sites of its window, clears calls, texels and ns, and
   frees the sites with no call in the window. state: 0 free, 1 being filled,
   2 ready. A call with no free entry counts in g_nvn_texel_sites_full. */
#define NVN_TEXEL_SITES 32
typedef struct {
    uint32_t state;
    uint32_t slot, kind;
    uint32_t width, height, format; /* the texture */
    uint32_t rw, rh;                /* the last call's region */
    uint64_t lr;
    uint64_t calls, texels, ns; /* this window */
    uint64_t calls_all;
} NvnTexelSite;
extern NvnTexelSite g_nvn_texel_sites[NVN_TEXEL_SITES];
extern uint64_t g_nvn_texel_sites_full;

static inline NvnCensus *nvn_census(const NvnPool *p)
{
    uint32_t s = p && p->magic == NVN_POOL_MAGIC ? p->slot : 0;
    return &g_nvn_census[s < NVN_CENSUS_POOLS ? s : 0];
}

typedef struct {
    uint32_t used;
    uint32_t ok;      /* img is initialized */
    uint32_t format;  /* NVN */
    uint32_t pool;
    uint32_t width, height;
    bool buffer;      /* NVN_TARGET_BUFFER: a deko3d buffer image (TIC 1D buffer) */
    uint8_t raw;      /* a candidate for Switch 2 tiled CPU data (nvn.c raw_*) */
    uint8_t tbuf_bpp; /* a texel buffer's bytes per texel (0: unknown) */
    /* ReadTexels on the CPU (nvn.c bl_cpu_read): 0 not checked yet, 1 read
       on the CPU with blocks of 1 << bl_tile_h GOBs, 2 GPU copies only;
       bl_tries: checks that could not decide; bl_why: why not logged. */
    uint8_t bl_state, bl_tile_h, bl_tries, bl_why;
    /* The texture's own swizzle (has_swizzle) and depth-stencil mode, which
       its views start from (o2n_nvn_view). */
    uint8_t swizzle[4], has_swizzle, dsmode;
    uint8_t samples, target; /* the texture's (multisample resolves) */
    /* Levels left out (NvnTex cut, texture_size): img is the chain from that
       level on, and width and height are that level's. */
    uint8_t cut;
    /* Finalized by the game; img stays for commands it recorded before
       (o2n/texkeep.h, nvn_dk.c NC_TEX_FINI). */
    uint8_t fini;
    DkImage img;
    uint64_t gpu, bytes; /* the storage's GPU address and size (GPU fault reports) */
    uint64_t ibytes;     /* img's size: bytes less the levels left out (cut) */
    int64_t poff;        /* the storage's offset in its pool */
    uint16_t top_kind;   /* its kind in the largest-textures list, + 1 (0: none) */
    /* P3R fork: its row in the live-texture census (nvn_dk.c g_tex_live), + 1 (0: none). */
    uint8_t live_row;
    /* P3R fork: the present (g_sgt_now) of its last bind as a render target, 0
       never (nvn_dk.c live_log: targets the game keeps but no longer draws into). */
    uint32_t rt_used;
    uint16_t top_gen;    /* that kind's generation when it was counted */
    uint16_t full_w, full_h; /* made smaller in place: the first size (NvnTex) */
    /* img's levels (from the cut on) and the layers a view counts in (cube
       faces for cube maps): target_view refuses a view past them. */
    uint8_t levels;
    uint32_t layers;
    /* Which texture this is: a number no other texture made in any slot
       has had (nvn_dk.c tex_init), so a record that names the slot can tell
       when the slot has been given to another texture since. */
    uint32_t gen;
    /* gpu_compression (P3R fork): img's compressible mapping (o2n_nvn_ximg_ctex), 0 if none. */
    uint64_t cmap;
} NvnTexHost;

typedef struct {
    uint32_t used;
    uint32_t state;   /* 0 never fenced, 1 fence submitted */
    DkFence fence;
    /* Fences of this sync queued by game threads, and of those the ones
       the service thread has run (queued queue work, NvnPost). */
    uint32_t posted, done;
    /* Its last fence was queued by the present gate's thread in a frame
       that is shown (gpu_sync_ahead: nvn_dk.c sync_poll). */
    uint32_t ahead;
    /* P3R fork: fences of this sync recorded in command buffers
       (nvnCommandBufferFenceSync, game threads) and of those the ones the
       replay has run (OP_FENCE): a sync wait is not answered before the
       queued work while one is pending (nvn_dk.c o2n_nvn_serve_early). */
    uint32_t cb_posted, cb_done;
    /* (12-24) cb_done of the newest of those the GPU was seen past, all its reports converted (nvn_dk.c sq_poll); NVN_SQ_NEVER added: a fence of another kind came since. */
    uint32_t passed;
    /* P3R fork (sf148): the queue whose list last fenced it (OP_FENCE; index + 1, 0 a queue-level fence or none) and
       that queue's submit count then (nvn_dk.c's fence wait census). */
    uint8_t sig_q;
    uint64_t sig_sub;
    uint32_t sig_seq; /* (sf436) the list of that queue it lies in (nvn_dk.c sync_held) */
} NvnSyncHost;

/* What a translated shader binds, from the shader pack. */
#define NVN_SH_MAX_BIND 32
typedef struct {
    uint8_t binding, slot;
} NvnBind;

/* A texture binding whose handle comes from the driver's bank 2 tables
   (nvn_pack.h O2nPackC2Tex). */
typedef struct {
    uint8_t binding, kind;
    uint16_t tex, samp;
} NvnC2Tex;

/* P3R fork, gpu_dither_skip (nvn_dk.c dith_*): a pixel shader of the pack's shaders.dither (workshop/dither_scan.py). */
typedef struct {
    uint64_t key;
    uint8_t kind;    /* 0: a dither fade, discarding only while the word is below 0.833299994; 1: only discards; 2 (sf215): a mask times the word;
                        3 (sf217): a translucent thing whose depth frame generation has to know; 5 (sf369): a wall that dissolves by its distance to the camera:
                        offset: where that begins, far_at: over how much more it is whole again */
    uint8_t bank;    /* the fade's hardware constant bank (game slot + O2N_PACK_CBUF_GAME) */
    uint16_t far_at;
    uint32_t offset; /* the fade word's byte offset in that uniform buffer */
} NvnDither;

/* P3R fork (sf172), gpu_early_z (nvn_dk.c ez_*): a pixel shader with a discard that writes no depth and stores nothing, as in the
   pack's shaders.earlyz (notes/early_z/make_kill.py): 24 bytes each, by key. */
enum {
    NVN_EZ_ANY,  /* any other discard */
    NVN_EZ_FADE, /* its only discard is the fade: nothing is left out while the word is at or above 0.833299994 */
    NVN_EZ_KILL, /* a G-buffer shader that tests a texture; kill: the same shader up to its last discard, without colours */
};
typedef struct {
    uint64_t key, kill;
    uint32_t offset;    /* the fade word's byte offset in its uniform buffer */
    uint8_t kind, bank; /* the fade's hardware constant bank (game slot + O2N_PACK_CBUF_GAME) */
    uint16_t pad;
} NvnEarlyZ;

typedef struct {
    DkShader shader;
    uint32_t dk_stage;
    uint32_t scratch; /* per_warp_scratch_sz of the module */
    uint64_t key;
    uint8_t ncbuf, ntex, nimg, nsbuf, nc2tex;
    NvnBind cbuf[16], tex[NVN_SH_MAX_BIND], img[8], sbuf[16];
    uint64_t c1_gpu; /* its own constants (bank 1), copied at load; 0 none */
    uint32_t c1_size;
    /* The NVN format of the texture bound at each image pair when it was
       last written to logs/shader-images.txt (nvn_dk.c note_image), 0 not
       yet. */
    uint16_t img_fmt[8];
    /* gpu_bisect (nvn_dk.c bisect_shader): 0 not looked up yet, 1 not
       listed, else 2 + its position in the list. */
    uint16_t bisect;
    /* In the table of loaded shaders (nvn_dk.c sh_keep): programs with its
       key share it, and it is freed at a device reset only. */
    uint8_t kept;
    uint8_t unseen; /* (sf265) gpu_unseen's (nvn_dk.c us_class): 0 not looked up yet */
    /* The generic attributes (bit = location) the module's hardware header
       says it reads and writes (nvn_dk.c sh_attrs); gs_pt: a pass-through
       geometry shader (O2N_PACK_GS_PASSTHROUGH); gs_short: nvn_dk.c gs_check
       logged that a program needs more than it forwards. */
    uint32_t attr_in, attr_out;
    /* P3R fork (the notes' link set, notes/link): the same per component (bit 0 x .. bit 3 w) for each
       location: a pixel shader's inputs (its input map's components that are not unused), another stage's inputs
       and outputs (the header's 4-bit maps). vsp_fits checks a whole-shader variant against the bound pixel
       shader with them. */
    uint8_t comp_in[32], comp_out[32];
    uint8_t gs_pt, gs_short;
    /* The hardware header's system values: a pixel shader's inputs (byte
       0x17: bit 0 primitive id, 1 layer, 2 viewport index); another
       stage's outputs (byte 0x35: the same bits, 3 point size) and clip
       distances (byte 0x48). For the geometry shader fold (nvn_dk.c
       fold_*). */
    uint8_t sv_in, sv_out, clip_out;
    /* A pass-through geometry shader's fold recipe (o2n/gsfold.h, the
       pack's shaders.gsfold), NULL none. */
    const O2nGsFold *fold;
    /* P3R fork: a one-pass point light shadow geometry shader's point fold
       entry (o2n/pointfold.h, the pack's shaders.pointfold), NULL none. */
    const O2nPfGs *pfold;
    /* P3R fork: a pixel shader's gpu_dither_skip entry (the pack's shaders.dither), NULL none. */
    const NvnDither *dither;
    void *fade_twin; /* an NvnShader: (sf214) its twin for the exact fade, looked for once (fade_asked) */
    uint8_t fade_asked;
    uint8_t lamp_asked;
    void *lamp_twin; /* an NvnShader: gpu_lamp_keep, its twin that marks the tiles it draws into, looked for once */
    /* P3R fork (sf172): a pixel shader's gpu_early_z entry (the pack's shaders.earlyz), NULL none. */
    const NvnEarlyZ *ez;
    /* P3R fork (sf173): what gpu_lod knows of a vertex shader (shaders.lod), NULL nothing. */
    const O2nLodVs *lod;
    uint64_t tex3d;       /* (sf312) its bindings that are 3D textures (gpu_volumes), a bit each; bit 63 a doubt; 0 none, or not asked */
    uint8_t modeln;       /* (sf332) it writes a shading model other than 0 and 1 into the G-buffer (nvn_dk.c k_modeln) */
    const void *mat;      /* (sf307) an FsMat (fsmat.h): the variants a material's constants may ask for (gpu_fs_mat), NULL none */
    uint32_t lean;        /* (sf327) its first row + 1 in the table of lean pairs (nvn_dk.c k_lean), 0 none */
    uint8_t lj;           /* (gpu_lamp_join) what it is among a shadowed light's pixel shaders (nvn_dk.c LJ_*), 0 none of them */
    const void *ck_class; /* (twins) a CkClass: what this vertex shader computes for gl_Position (ck_class.h), NULL not known */
    uint8_t z_out;        /* (twins) a pixel shader that writes the depth */
    uint8_t pt;           /* (sf349) gpu_portrait: which of its pixel shaders (portrait.h), 0 none */
    uint8_t ml;           /* (sf528) gpu_menu_lean: which of its pixel shaders (nvn_dk.c ML_IS_*), 0 none */
    NvnC2Tex c2tex[]; /* nc2tex of them, allocated with the shader */
} NvnShader;

typedef struct {
    uint32_t used;
    uint32_t n;
    uint64_t key[NVN_STAGES];
    uint8_t keyed[NVN_STAGES];
    uint32_t state;   /* 0 not loaded, 1 loaded, 2 incomplete (a stage missing) */
    uint32_t dk_mask; /* DkStageFlag mask of the loaded stages */
    NvnShader *sh[NVN_STAGES];
    /* Each stage's own constants in the game's code (the c1 segment, control
       +0x40..+0x44): CPU address and size, set by nvnProgramSetShaders. Valid
       only while the code is there: the copy the service thread made when the
       shader was first seen (NC_SHADER_SEEN, before the code pages are given
       back) is used first. */
    uint64_t c1[NVN_STAGES];
    uint32_t c1n[NVN_STAGES];
    /* With present_gate_keep (nvn_dk.c keep_draw): 0 not looked up since
       the load, 1 a shader of it is listed, 2 none is. Service thread. */
    uint8_t pg_keep;
    uint8_t cut_hold; /* (gpu_lamp_join) its pixel shader is a shadowed lamp's: 1 the clear of the mask, 2 a pass into it (nvn.c cut_ask) */
} NvnProgHost;

/* P3R fork, gpu_alpha_scissor (nvn_dk.c as_*): a colour texture whose alpha is known to be 0 outside a rectangle of
   window coordinates (the space of viewports and scissors): x0, y0 to x1, y1 exclusive, empty when x0 >= x1 or
   y0 >= y1. tex 0: the entry is free. */
#define NVN_AS_ENTRIES 4
#define NVN_AS_BAND 24u  /* (sf291) rows of a band ... */
#define NVN_AS_BANDS 48u /* ... and the most a picture has */
typedef struct {
    uint32_t tex, gen;   /* the texture slot and its gen (NvnTexHost) */
    uint64_t lo, hi;     /* its storage's GPU range */
    uint32_t w, h;       /* its size */
    uint32_t x0, y0, x1, y1;
    uint32_t used;       /* the queue's record count at its last use: the least recently used goes first */
    uint32_t npend;      /* (sf93) draws that grow it and whose bounds are not worked out yet (nvn_dk.c AscPend) */
    uint32_t area;       /* (sf291) pixels in the bands */
    uint16_t s[NVN_AS_BANDS][2]; /* (sf291) each band's columns, from and to (exclusive), none where from >= to; x0 to y1 is the box round them */
} NvnAlphaRect;

#define NVN_DIRTY_GFX 1u
#define NVN_DIRTY_COMPUTE 2u

/* Replay state of one queue: NVN state persists across command buffers. */
typedef struct {
    uint64_t ubo[6][16][2];  /* per NVN stage: game slot -> addr, size */
    /* P3R fork: gpu_ubo_snap = redirect: per NVN stage and slot, the game's uniform buffer whose bind-time copy the
       slot is bound to (the queue's own area, nvn_dk.c ua_*), 0 none. */
    uint64_t ubo_src[6][16];
    uint32_t ubo_src_n[6][16];
    /* P3R fork: per NVN stage, the shader resource view table bound at slot
       O2N_PACK_SRV_UBO as it was at its bind (OP_SRV_SNAP); srv_snap_ok 0:
       none for the bind in place, the replay reads the game's memory. */
    uint8_t srv_snap[6][NVN_SRV_SNAP_MAX];
    uint32_t srv_snap_n[6];
    uint8_t srv_snap_ok[6];
    /* P3R fork (sf136, zero tax): srv_extents' answers per NVN stage and table index (below NVN_SRV_MEMO), good only
       while the stage's table is the one they were read from (srv_ver, bumped by every change of it) and the GPU
       blocks are as they were (the block index's seqlock count); ver holds srv_ver + 1, so 0 is empty. */
    uint32_t srv_ver[6];
    struct {
        uint32_t ver, spans;
        uint64_t addr;
        uint32_t size;
    } srv_memo[6][NVN_SRV_MEMO];
    uint64_t ssbo[6][16][2];
    uint64_t tex[6][32];
    uint64_t img[6][8];
    /* Per NVN stage: separate texture and sampler handles
       (nvnCommandBufferBindSeparateTexture/Sampler), which the driver keeps
       in bank 2 (nvn_dk.c c2_word). */
    uint32_t septex[6][128], sepsamp[6][128];
    /* Per NVN graphics stage: the bank 2 bytes [c2_lo, c2_hi) the binds
       changed since that stage's part of the queue's block was last brought
       up to date (nvn_dk.c c2_stage); empty when c2_lo >= c2_hi. */
    uint16_t c2_lo[6], c2_hi[6];
    /* Per deko3d graphics stage: the program slot bound there (NVN binds a
       program for the stages of a mask, so each stage can come from another
       program), 0 none. */
    uint32_t gprog[DkStage_MaxGraphics];
    /* P3R fork (sf139, zero tax): while one draw record is replayed (dsh_on), each graphics stage's shader as it was
       looked up once at the record's start (nvn_dk.c stage_shader); 0 at every other record. */
    void *dsh[DkStage_MaxGraphics];
    uint8_t dsh_on;
    uint32_t cprog;          /* bound compute program slot (its own bind point) */
    uint32_t dirty;          /* NVN_DIRTY_*: bindings to redo before the next draw/dispatch */
    uint64_t tex_pool[2];    /* last texture/sampler descriptor sets: addr, count (for */
    uint64_t samp_pool[2];   /* a dispatch on the big-scratch queue) */
    DkViewport vp[16];
    DkRasterizerState rast;
    uint32_t rast_discard;
    uint8_t stencil_mask[2], stencil_ref[2], stencil_vmask[2];
    /* Per deko3d graphics stage: its shader needs more scratch than the queue. */
    uint8_t gover[DkStage_MaxGraphics];
    /* A graphics stage was bound since the last draw: nvn_dk.c gs_check runs
       at the next one. */
    uint8_t gs_check;
    /* The driver's constant bank 0 for this queue's graphics stages (nvn_dk.c
       c0_stage): the queue's block (0: none), and what the commands recorded
       so far put in it: each stage's storage buffer table (valid when
       c0_valid) and the vertex stage's base instance. */
    uint64_t c0_gpu;
    uint32_t c0_rows[DkStage_MaxGraphics][16][4];
    uint8_t c0_valid[DkStage_MaxGraphics];
    uint32_t c0_base_instance;
    /* gpu_tiled_cache (nvn_dk.c tc_apply): the game's last tiled cache
       request (0 none yet, 1 enable, 2 disable), what the queue last sent the
       GPU (0 nothing, 1 enable, 2 disable), and the window (tc_gen) that was
       sent for. */
    uint8_t tc_req, tc_hw;
    uint32_t tc_gen;
    /* Dynamic state the replay applies itself: depth clamp (ORed into each
       rasterizer state), render / compute / copy disabled (1: skip them). */
    uint8_t depth_clamp, render_off, compute_off, copy_off;
    /* SetRenderEnableConditional: the 3D engine's condition mode (3 or 4;
       0 none) and its counters' address, set again at each list's start
       and taken off at its end (nvn_dk.c replay_list). */
    uint8_t cond_mode;
    uint64_t cond_addr;
    /* NVN2 SetProvokingVertexMode: 0 as the polygon state says, 1 the first
       vertex, 2 the last (nvn_dk.c rast_bind). */
    uint8_t provoking;
    /* The submit being replayed belongs to a frame the present gate does not
       show (NVN_SUBMIT_UNSHOWN): the work the shown frames repeat is left
       out (nvn_dk.c unshown_drops). */
    uint8_t unshown;
    /* For that: the bound targets' key, the pass key (the targets and
       viewport 0's origin), the frame its mark or decision is for (the
       shown frame being made; with bit 31, the last shown frame, for a frame
       not shown) and the decision. */
    uint8_t pass_drop;
    uint32_t pass_gen;
    uint64_t rt_key, pass_key;
    /* The bound render targets and scissor 0, put back after a texture
       clear (nvn_dk.c clear_texture). */
    uint8_t have_rt, have_sc0;
    RecRenderTargets last_rt;
    /* The gen of each of last_rt's textures when they were bound (0: the
       depth target, then the colour targets): the put-back after a texture
       clear leaves out a target whose slot holds another texture now. */
    uint32_t last_rt_gen[9];
    DkScissor sc0;
    /* For the geometry shader fold (nvn_dk.c fold_*): every scissor as the
       game set it (deko3d's first ones are 0 to 0xFFFF), the viewports it
       set (bit = index), and the layers of the bound targets (the fewest
       of any of them; 0 none bound). */
    DkScissor sc[16];
    uint16_t vp_set;
    uint16_t rt_layers;
    uint32_t vp_swz[16]; /* each viewport's swizzle as ST_VIEWPORT_SWIZZLE words */
    /* The draw being sent: 0 as it is, else its copies (each one's
       viewport and layer). fold_live: viewport 0, scissor 0 or the layer
       register hold a copy's values (then fold_hw_vp: whose viewport and
       scissor, fold_hw_layer: the register's value); gs_off: the fold
       left the geometry stage empty. */
    uint8_t fold_n, fold_live, gs_off, fold_hw_vp;
    /* P3R fork, gpu_dither_skip (nvn_dk.c dith_*): the bound target set has a depth target and no colour target;
       fs_off: a draw went out with the pixel stage empty and the game's pixel shader is not on the GPU. */
    uint8_t rt_depth_only, fs_off;
    const NvnShader *fade_twin; /* (sf214) the draw being sent fades in the scene's depth pass: its pixel shader's twin (fade_again), NULL: it does not */
    uint8_t fade_kind3;         /* (sf218) it is a translucent thing's instead */
    const NvnDither *fade_wall; /* (sf369) ... or a wall's, if it is near enough */
    bool fade_own; /* (sf379) fade_twin: a sign's, which fades by an opacity of its own */
    bool fade_late;             /* (sf348) it is a draw into the G-buffer of somebody the depth pass did not mark */
    uint64_t fade_at;           /* (sf348) where its fade word lies: a material of its own for everybody who fades */
    float fade_word;
    /* P3R fork, gpu_vs_probe (nvn_dk.c vsp_*): a variant is bound in place of the game's vertex shader (vsp_cur:
       which one, while vsp_on). */
    uint8_t vsp_on;
    const NvnShader *vsp_cur;
    /* gpu_vs_probe = check (P3R fork, nvn_dk.c vsp_check): the variants a and b of the draw about to go out with the
       game's vertex shader in a running dump, replayed against its depth after it; NULL none. */
    const NvnShader *vck_a, *vck_b;
    /* gpu_fs_split (P3R fork, nvn_dk.c fsp_*): what the pixel stage holds (0 the game's or nothing, 1 a c1, 2 a c2),
       which variant, and the c2 the draw about to go out is drawn again through (NULL none). */
    uint8_t fsp_bound;
    uint8_t alt_masked; /* (sf290) alt_pick: colour targets 1 and on are shut */
    uint8_t veil_over;  /* (sf290) the draw that comes is a blur over the window's picture (veil_over) */
    uint8_t join_now;   /* (sf291) the draw that comes is the last of three that go out as one (hj_draw) */
    uint8_t gbm_at;     /* (sf332) the G-buffer's B among the bound targets, + 1; 0 not bound */
    uint8_t vol_cut;    /* (sf293) the draw that comes has scissor 0 cut to g_vol.cut (vol_draw) */
    /* gpu_fs_split: a statistics counter (samples passed and the like) was reset or reported since the target set was
       bound: a query may span the draw, which the split would count twice (the notes), so no draw splits then. */
    uint8_t fsp_stats;
    /* (sf124) gpu_sun_gate (nvn_dk.c sg_*): the draw about to go out is the sun's light through the counting variant, so
       a samples-passed pair goes around it */
    uint8_t sg_draw;
    /* (sf172) gpu_early_z (nvn_dk.c ez_*): how the draw about to go out is sent: 0 as the game does, 1 with the depth test before
       the pixel shader, 2 in two steps, the first through ez_sh. */
    uint8_t ez;
    const NvnShader *ez_sh;
    const NvnShader *fsp_cur, *fsp_c2;
    /* P3R fork, gpu_alpha_scissor (nvn_dk.c as_*): the colour textures whose alpha is known to be 0 outside a
       rectangle (emptied at each submit's start) and how many are in use; as_rt_ok: the bound target set is one
       colour target that can hold one (RGBA8 or BGRA8, one sample, one layer, level 0, no depth target); as_stats: a
       statistics counter was reset or reported since the target set was bound (no draw is cut then); as_cut:
       scissor 0 holds a cut, the game's goes back after the draw. */
    NvnAlphaRect as_e[NVN_AS_ENTRIES];
    uint8_t as_live, as_rt_ok, as_stats, as_cut;
    uint8_t fold_vp[16];
    uint16_t fold_layer[16];
    uint32_t fold_hw_layer;
    /* P3R fork, the point fold (nvn_dk.c pf_*): the draw being sent goes
       through this folded vertex shader (NULL: not a point fold), with face
       k's matrix rows in pf_m[k]; pf_bound: the vertex shader the fold bound
       on the GPU in place of the game's (NULL: the game's is there). */
    const NvnShader *pf_fvs;
    const NvnShader *pf_bound;
    uint32_t pf_m[O2N_PFOLD_FACES][16];
    /* P3R fork, gpu_quad_clear (nvn_dk.c qc_draw): the colour state, target
       0's blend state and the channel mask as the game set them (have_qc:
       bit 0 colour, 1 blend, 2 mask set since the queue was made), vertex
       attributes 0 and 1, vertex buffer 0 and stream 0's stride. */
    uint8_t have_qc;
    uint32_t blend_word[8]; /* (state_keep) every target's blend as the game set it last */
    uint8_t blend_known;    /* ... by target */
    uint32_t qc_color, qc_blend0, qc_chmask, qc_attr[2], qc_stride0;
    /* P3R fork (sf163), gpu_framegen: the blend states of the targets after the first as the game set them (have_made_blend, a bit
       each), put back when the made pictures are not bound there any more. */
    uint32_t qc_made_blend[NVN_FG_MADE];
    uint8_t have_made_blend;
    uint64_t qc_vb0, qc_vb0_size;
    /* P3R fork (the blend check, nvn_dk.c blend_check): the game's vertex attribute state (DkVtxAttribState words),
       vertex stream state (DkVtxBufferState pairs) and vertex buffers as it bound them last, kept across submits
       as the GPU keeps them; and the blend table row of the draw being prepared (NvnBlendRow, 0 none). */
    uint32_t va_words[32], va_n;
    uint32_t vs_words[32], vs_n;
    uint64_t vb_addr[16];
    uint32_t vb_size[16];
    const void *bck;
    /* The bound depth/stencil state (have_ds: one was bound since the
       queue was made) and whether the depth bounds test is on, for
       nvn_dk.c scene_stretch_find. */
    uint8_t have_ds, depth_bounds;
    float db[2]; /* (sf317) its two bounds */
    DkDepthStencilState ds;
    /* (sf162) the game's multisample state asks for more than one sample or for coverage tricks (nvn_dk.c t3_inline_why) */
    uint8_t ms_odd;
    /* (sf94) gpu_velocity_bias: whether the GPU has the runtime's depth bias now (vb_plan), and the game's own (NVN's
       SetPolygonOffsetClamp: slope factor, units, clamp), sent back after it. */
    uint8_t vb_now;
    float pbias[3];
    /* Set at each submit (nvn_dk.c submit): whether the present gate is on
       (it never changes after the setup; read once a submit, not a record). */
    uint8_t pgate;
    /* State a frame not shown set and the GPU has not got yet (nvn_dk.c
       held_send): empty outside such a submit. */
    O2nHeld held;
    /* P3R fork, gpu_lut_keep (nvn_dk.c lk_*): a bound colour or depth target
       lies over the kept grading table's memory (set at each bind of the
       targets, and by the table's own draw), and the draw being replayed is
       the table's own (draw_ready leaves it out of the writes it notes). */
    uint8_t lk_rt_over, lk_this;
    /* (sf165) gpu_sun_cache (nvn_dk.c suc_*): 0 the bound target is not the sun's map, 1 the next draw may be another cascade's,
       2 its cascade is known. */
    uint8_t suc;
} NvnReplayState;

typedef struct {
    uint32_t used;
    uint32_t flags;
    DkQueue q;
    DkCmdBuf cb;
    NvnReplayState rs;
    uint64_t submits, records, draws, skipped_draws;
    uint32_t scratch; /* per-warp scratch of the deko3d queue */
    bool main;        /* the queue with the pack's graphics scratch (nvn_dk.c) */
    uint32_t in_error; /* the deko3d queue was in its error state at a submit
                          (nvnQueueGetError reads it on a game thread) */
    /* A diagnostic (nvn_dk.c compute_order): compute work was sent on this queue
       since its last barrier that waits for it, and the bits of the game
       barriers since that work. Service thread. */
    bool cs_open;
    uint32_t cs_bits;
    uint64_t cs_keys[8]; /* the open stretch's distinct compute shaders (the first 8) */
    uint8_t cs_nkeys;
    /* gpu_barrier_elide (nvn_dk.c be_*): 1 when the queue did only draws and
       clears into its bound targets since the last ordering barrier it sent
       (0: other work since, or none sent); the barrier held back (a DkBarrier,
       0 none) and its cache invalidations; the invalidations the last sent
       ordering barrier carried. Service thread. */
    uint8_t be_state, be_pend;
    uint32_t be_pend_inv, be_inv;
    /* gpu_barrier_merge (nvn_dk.c bm_*): the game barriers held since the
       last record that did work, their bits OR-ed, and how many. Service
       thread. */
    uint32_t bm_bits, bm_n;
    /* A compute dispatch was sent on this queue (or for it, big dispatches)
       since the last ordering barrier, which then invalidates the texture
       and shader caches too (nvn_dk.c barrier). Service thread. */
    bool cs_wrote;
    /* Copy engine work (deko3d's buffer and image copies) was sent on this
       queue since its last DkBarrier_Full (nvn_dk.c ce_wait): a barrier that
       orders primitives waits for the 3D and compute engines only, not for
       the copy engine. Service thread. */
    bool ce_pend;
} NvnQueueHost;

/* Swapchain images at most: as many as the game's window has textures
   (NVN games ask for 2 or 3), so a game that renders ahead of the display
   (triple buffering) can; 4 with gpu_swapchain_images = 4 (the Switch 1
   NVN driver allows 4 textures in a window). P3R fork (sf163): 5 for
   gpu_framegen (two pictures a frame: one shown, two waiting, two drawn). */
#define NVN_SC_IMAGES_MAX 8 /* (sf196) 8 with two made pictures: one shown, three waiting, three drawn, one more */

typedef struct {
    uint32_t used;
    int32_t ntex;
    uint32_t tex[NVN_WINDOW_TEXTURES]; /* texture slots */
    int32_t next;
    int32_t interval;
    int32_t crop[4];
    DkSwapchain sc;
    DkMemBlock mem;
    DkImage images[NVN_SC_IMAGES_MAX];
    uint32_t nimg;       /* swapchain images: the game's texture count, 2..NVN_SC_IMAGES_MAX */
    int32_t sc_interval; /* the swap interval the swapchain has */
    uint32_t img_w, img_h; /* the swapchain images' size */
    uint32_t width, height; /* the part of them shown: the crop, the present's target */
    uint64_t presents;
    /* P3R fork (sf141, gpu_present_direct; nvn_dk.c pd_*): the swapchain image this frame's window texture is drawn
       into in its place (-1 none), that texture's slot and the queue that took the image (its command buffer waits
       for it); the image and texture slot of the last frame presented so (the port menu's grab puts the picture
       back into the texture); a read of the window texture was seen (off for the boot). Service thread. */
    int32_t pd_img;
    uint32_t pd_tex, pd_qi;
    int32_t pd_last_img;
    uint32_t pd_last_tex;
    bool pd_broken;
    /* (sf143) by texture index: the textures whose last frame went out from a swapchain image (they hold an older
       picture; a read of one gets its picture back first, or is a read of a picture gone), the textures written in
       place since the last present (no image is taken for one then: the frame would be split); the frame being drawn
       went on in its texture (abandoned: the present copies it). */
    uint8_t pd_stale, pd_inplace;
    bool pd_abandon;
    /* The acquire's fence: deko3d's dkCmdBufWaitFence keeps the fence's address and reads it when the list is
       submitted, so it lives here, not on the stack (exp280: a stack fence made that submit fail, BadState). */
    DkFence pd_fence;
    /* P3R fork (sf163, gpu_framegen; nvn_dk.c fg_*): the images of the fg_n made pictures this frame shows before its own, in the
       order of their times (sf196: up to NVN_FG_MADE), and the fences of their acquires; the spare_n images that were taken and not
       shown, used by the next takes; libnx's window, which lets one image out at a time by itself (win_take, win_show). Service
       thread. */
    int32_t fg_img[NVN_FG_MADE], spare[NVN_FG_MADE + 1u];
    uint32_t fg_n, spare_n;
    DkFence fg_fence[NVN_FG_MADE];
    struct NWindow *nwin;
} NvnWinHost;

typedef struct {
    O2nSpin lock;
    bool device_up;             /* the deko3d device exists */
    uint32_t origin, depth;     /* NVN modes the device was made with */
    DkDevice dev;
    void *native_window;        /* the runtime's NWindow */
    NvnPoolHost pools[NVN_MAX_POOLS];
    uint32_t pools_top;         /* the highest pool slot taken so far */
    NvnQueueHost queues[NVN_MAX_QUEUES];
    NvnSyncHost syncs[NVN_MAX_SYNCS];
    NvnWinHost wins[NVN_MAX_WINDOWS];
    NvnTexHost *tex[NVN_TEX_BLOCKS];
    NvnProgHost *prog[NVN_PROG_BLOCKS];
    /* counters, for the log */
    uint64_t pool_bytes;        /* bytes of game memory made into memory blocks */
    uint32_t pools_made, textures, programs, programs_missing;
    uint32_t unsupported[OP_COUNT];
} NvnState;

extern NvnState g_nvn;

/* Slots are taken lowest first, so every pool in use is at or below the
   highest slot taken so far: loops over the pool table stop there. */
static inline uint32_t nvn_pools_top(void)
{
    return __atomic_load_n(&g_nvn.pools_top, __ATOMIC_ACQUIRE);
}

/* A 1x1 white texture and a default sampler, made with the device: written
   into the driver-reserved descriptors of every pool and in place of
   textures that have no image, so the GPU never reads an empty descriptor. */
extern DkImageDescriptor g_nvn_dummy_tex;
extern DkSamplerDescriptor g_nvn_dummy_samp;
extern bool g_nvn_dummy_ok;
#define NVN_RESERVED_DESCRIPTORS 256 /* device info 0x11 / 0x12 */

/* P3R fork: a texture slot freed outside the service thread's tex_free (nvn_dk.c tfb_*). */
void o2n_nvn_tex_slot_freed(uint32_t slot);
/* P3R fork, gpu_texinit_post (nvn_dk.c tpo_*): on the game's thread, a buffer texture it may make itself without
   waiting for the service thread: the slot, the host record and the image, the bookkeeping posted. 0: not such a
   texture (the caller makes the usual call); else the slot, with *size and *gpu as NC_TEX_INIT gives them. */
uint32_t o2n_nvn_tex_post(const NvnTex *t, uint64_t site, uint64_t *size, uint64_t *gpu);
/* (sf184) the live switch (bit 0 made on the game's thread, bit 1 made by the service thread and compared), what happened
   since the start, and the comparison of a texel buffer the service thread just made. */
enum { O2N_TPO_MADE, O2N_TPO_REFUSED, O2N_TPO_SAME, O2N_TPO_DIFFERS, O2N_TPO_WAKES, O2N_TPO_WAKES_TEX, O2N_TPO_N };
extern volatile uint32_t g_o2n_tpo_on;
extern uint64_t g_o2n_tpo_n[O2N_TPO_N];
void o2n_nvn_tex_post_check(const NvnTex *t);
/* nvn_vpool.c: whether the carrier block exists (made at the first texture that needs it), and whether a layout
   is of the pitch page kind (a texel buffer: its image needs no mapping of its own). */
bool o2n_nvn_carrier_ready(void);
bool o2n_nvn_layout_pitch(const DkImageLayout *l);

static inline NvnTexHost *nvn_tex_host(uint32_t slot)
{
    if (slot == 0 || slot > NVN_TEX_BLOCK * NVN_TEX_BLOCKS) {
        return 0;
    }
    NvnTexHost *b = __atomic_load_n(&g_nvn.tex[(slot - 1) / NVN_TEX_BLOCK], __ATOMIC_ACQUIRE);
    return b ? &b[(slot - 1) % NVN_TEX_BLOCK] : 0;
}

static inline NvnProgHost *nvn_prog_host(uint32_t slot)
{
    if (slot == 0 || slot > NVN_PROG_BLOCK * NVN_PROG_BLOCKS) {
        return 0;
    }
    NvnProgHost *b = __atomic_load_n(&g_nvn.prog[(slot - 1) / NVN_PROG_BLOCK], __ATOMIC_ACQUIRE);
    return b ? &b[(slot - 1) % NVN_PROG_BLOCK] : 0;
}

/* --- service-thread operations (nvn_dk.c), called through o2n_gfx_run ------ */

/* NC_SUBMIT flags. UNSHOWN: a submit made during a frame the present gate
   does not show (nvn.c): its replay leaves out the drawing (nvn_dk.c
   unshown_drops). */
#define NVN_SUBMIT_UNSHOWN 0x1u
/* (gpu_cut, o2n/bindfast.h) A piece of a longer list: the next submit of this queue goes on where it ends. The replay leaves its
   deko3d list open for it (nvn_dk.c submit), so a cut costs no list of the ring and no drain of the GPU. */
#define NVN_SUBMIT_MORE 0x2u

/* The present gate (nvn.c): frames per shown frame, which the service
   thread sets from the shown frames' timing; whether game.ini has one; the
   frames the latest present ended (0: no gate). */
extern uint32_t g_pg_k, g_pg_kmax;
/* present_gate_keep (boot): the compute shaders frames not shown run; with
   any, those frames run nothing else but copies, sync and state. */
extern uint64_t g_pg_keep[O2N_PGATE_KEEP_MAX];
extern uint32_t g_pg_nkeep;
/* The gate's frames so far: not shown because the game would not show them,
   and shown though the game would not (o2n/pgate.h). Any thread (a log). */
void nvn_pgate_cycle(uint64_t *waited, uint64_t *forced);
/* The scene GPU time hook (nvn.c): the figure and the present it timed,
   the presents so far, the fps limit, its reads and holds (over, under). */
extern uint64_t g_sgt_ns, g_sgt_of, g_sgt_now, g_sgt_reads, g_sgt_holds[2];
extern uint32_t g_sgt_fps;
extern uint32_t g_sgt_aim; /* scene_aim, 50..100 (nvn.c) */
extern uint64_t g_live_word, g_live_moves[2]; /* the live scene size (nvn.c) */
extern uint32_t g_live_on;
bool nvn_pgate_on(void);
uint32_t nvn_pgate_group(void);
/* NC_PRESENT a[3]: bits 0..7 the refreshes the present is held for at least
   (the present gate's group it ends; 0: none), bits 8..15 the steps of a
   frame of several steps (frame_steps; 0: not such a frame, the hold is
   then a gate group). */
#define NVN_PRESENT_PACK(hold, steps) ((uint64_t)(hold) | (uint64_t)(steps) << 8)
#define NVN_PRESENT_HOLD(a) ((uint32_t)(a) & 0xFFu)
#define NVN_PRESENT_STEPS(a) ((uint32_t)((a) >> 8) & 0xFFu)
/* frame_steps (nvn.c): whether game.ini has the line; the frames so far by
   their steps, the gaps, and the least and most steps. Any thread (a log). */
bool nvn_steps_on(void);
void nvn_steps_counts(uint64_t by_k[O2N_PGATE_KMAX + 1], uint64_t *gaps, uint32_t *k_min,
                      uint32_t *k_max);
/* Frames of one step since the last call, by where the profile's code says
   they come from (up to max places, most seen first not promised), those
   with no place, those past the table, and frames that could take several
   steps but the present gate began as not shown. Returns the places
   written. The frame pacing report. */
uint32_t nvn_steps_where_take(uint32_t *where, uint32_t *n, uint32_t max, uint32_t *none,
                              uint32_t *other, uint32_t *skipped);
/* The frame trace (nvn.c, diagnostics; nothing while no round runs): the
   service thread's side. NVN_FT_SV_ACQUIRE: a present's swapchain image
   came (a: microseconds the acquire waited, b: the image); NVN_FT_SV_REPLAY:
   the replay of a submit ended (a: lists, b: microseconds it took). Then
   what that replay's time held (microseconds; NVN_FT_NUS packs a count in
   the top 8 bits): NVN_FT_SV_CPU (a: the service thread's CPU time, b: its
   waits for command memory), NVN_FT_SV_GPU (a: its hand-offs to the GPU,
   b: the GPU blocks it made), NVN_FT_SV_LOAD (a: its shader loads, b: their
   reads of the shader pack). NVN_FT_SV_FRAME: a presented frame's GPU
   timestamps were read (a: its GPU busy time, b: the time since its
   present). nvn_ft_active: a round is being recorded. */
enum {
    NVN_FT_SV_ACQUIRE = 1,
    NVN_FT_SV_REPLAY = 2,
    NVN_FT_SV_CPU = 3,
    NVN_FT_SV_GPU = 4,
    NVN_FT_SV_LOAD = 5,
    NVN_FT_SV_FRAME = 6,
};
#define NVN_FT_NUS(n, us)                                                                    \
    ((uint32_t)((n) < 255u ? (n) : 255u) << 24 | (uint32_t)((us) < 0xFFFFFFu ? (us) : 0xFFFFFFu))
void nvn_ft_service(uint32_t what, uint32_t a, uint32_t b);
bool nvn_ft_active(void);

typedef struct {
    uint32_t op;
    uint32_t result;
    uint64_t a[6];
    const void *p[4];
    void *out[2];
} NvnCall;

/* Queued queue work: submits,
   fences, queue waits and presents return to the game once queued; the
   service thread runs them in order (nvn_dk.c o2n_nvn_post_step) while the
   game goes on. Game threads add under lock (nvn.c post); the service thread
   alone moves tail. A submit's handles are copied into its entry. */
/* (sf321) The school's corridor queues 344 texel buffers' ends a frame. With 64 places the game's RHI thread stood 2.2 ms of every frame in post()'s sleeps while the service thread replayed (exp444: 262 of 4200 visits of the profile,
   "waited for room" some 2000 times in each summary), and the render thread behind it, before the frame's first command list. 232 bytes each. */
#define NVN_POST_SLOTS 1024u /* a power of two */
#define NVN_POST_HANDLES 16u
/* Presents queued and not yet run at most: a game that paces itself only by
   presenting waits here, as it would for a window texture on the console. */
#define NVN_POST_PRESENTS_AHEAD 2u
typedef struct {
    NvnCall c;
    uint64_t handles[NVN_POST_HANDLES];
} NvnPostEntry;
typedef struct {
    uint32_t lock;  /* game threads: 0 free, 1 held, 2 held with waiters */
    uint32_t on;    /* gpu_async_submit and the service thread up */
    uint32_t head;  /* entries added (game threads, under lock) */
    uint32_t tail;  /* entries run (service thread) */
    uint64_t posts[5];        /* entries added: submits, fences, queue waits, presents,
                                 texture and sync finalizes */
    uint32_t subs_posted;     /* submits queued (game threads, under lock) ... */
    uint32_t subs_run;        /* ... and run (service thread) */
    uint32_t presents_posted; /* presents queued (game threads, under lock) */
    uint32_t presents_run;    /* presents run (service thread; waited on) */
    uint32_t presents_most;   /* most queued and not run at once since the last summary */
    uint64_t present_waits;   /* presents that waited for an earlier one to run */
    uint64_t sync_calls;      /* calls made synchronously that could have queued */
    uint64_t full_waits;      /* adds that waited for room */
    NvnPostEntry e[NVN_POST_SLOTS];
} NvnPost;
extern NvnPost g_nvn_post;

/* The GPU memory blocks the runtime gave the game, tagged with their pool's
   slot: whole-pool blocks (and a shader code pool's address, a virtual
   pool's range) and every partial block (nvn.c, game_buf_addr). Each keeps
   the pool offset its block starts at, in 4 KiB units (NVN_SPAN_OFF_NONE:
   none fits), for the CPU address of GPU memory (nvn_dk.c gpu_cpu_span).
   The service thread writes it (o2n_nvn_gpu_span_add/drop), game threads
   read it. */
#define NVN_SPAN_OFF_NONE UINT32_MAX
extern O2nSpanSet g_nvn_gpu_spans;
void o2n_nvn_gpu_span_add(uint32_t slot, uint64_t gpu, uint64_t size, uint64_t off);
void o2n_nvn_gpu_span_drop(uint32_t slot);
/* Buffer addresses in 2 MiB the game's pool memory shares (game threads add
   up; the frame pacing report reads them): looked up, found by the index's
   binary search or by the walk over every pool, and the ticks they took. */
extern uint64_t g_nvn_addr_slow, g_nvn_addr_walks, g_nvn_addr_ticks;
extern uint64_t g_nvn_texinit_calls, g_nvn_texinit_ticks;
extern uint8_t g_nvn_kind_cache;
extern uint64_t g_nvn_kind_skips, g_nvn_kind_mods;

enum {
    NC_DEVICE = 1,      /* make the deko3d device (origin, depth in a[0], a[1]) */
    NC_POOL_BLOCK,      /* a[0] pool slot: make its memory block (a[1] 1: destroy it,
                           2: give back what was never written, o2n/giveback.h) */
    NC_QUEUE_INIT,      /* a[0] queue slot, a[1] flags */
    NC_QUEUE_FINI,
    NC_SUBMIT,          /* a[0] queue slot, a[1] n, a[2] NVN_SUBMIT_*, p[0] handles */
    NC_QUEUE_FENCE,     /* a[0] queue, a[1] sync slot */
    NC_QUEUE_WAIT,      /* a[0] queue, a[1] sync slot */
    NC_QUEUE_FINISH,    /* a[0] queue, a[1] 0 first call / 1 again; result 1: not yet */
    NC_SYNC_POLL,       /* a[0] sync slot, a[1] timeout ns, a[2] 1: from the present gate's
                           thread in a frame that is not shown; result: NVN_SYNC_* */
    NC_TEX_INIT,        /* p[0] NvnTex (filled by the caller), a[3] the game's return
                           address; out: slot in a[0] */
    NC_TEX_FINI,        /* a[0] slot */
    NC_SAMPLER_DESC,    /* p[0] NvnSamplerParams, out[0] DkSamplerDescriptor */
    NC_WIN_INIT,        /* a[0] window slot */
    NC_WIN_FINI,
    NC_PRESENT,         /* a[0] queue, a[1] window, a[2] index */
    NC_PROG_FREE,       /* a[0] program slot */
    NC_PROG_BLOCK,      /* a[0] block of the program table to make */
    NC_DEVICE_RESET,    /* close the device if no queue, window or pool block is left */
    NC_GUARD_TEST,      /* self-test: provoke a deko3d error; result 0 if the guard caught it */
    NC_TEXELS,          /* a[1] texture slot, a[2] 1 read; p[0] view or NULL, p[1] region,
                           p[2] rows to write, out[0] rows read (packed); a read with
                           a[3] a CPU address, a[4] a length: those bytes copied to
                           out[1] right after the GPU copy */
    NC_RANGE,           /* a[0] pool slot, a[1] offset, a[2] size: GPU address of that
                           range in a[3] (a partial block made if needed), 0 on failure */
    NC_SYNC_SIGNAL,     /* a[0] sync slot: fence it on the first live queue */
    NC_SHADER_SEEN,     /* a[0] CPU address, a[1] size: shader code that is keyed (and its
                           key cached); a[4] 1: what only such code fills may be given
                           back (lazy memory; the game's own with own-memory reclaims) */
    NC_CS_TEST,         /* self-test: run the compute shader tests on the card
                           (nvn_cstest.c); result: the number that failed */
    NC_GPU_BENCH,       /* self-test: time draw commands on the GPU (nvn_bench.c); its
                           result is its log lines */
    NC_VMAP,            /* a[0] virtual pool slot, a[1] n, p[0] NvnVmapReq[n]: map and
                           unmap pages (nvnMemoryPoolMapVirtual) */
    NC_SYNC_FINI,       /* a[0] sync slot: free it (queued after the work that uses it) */
    NC_MENU,            /* P3R fork (sf108): p[0] O2nPmJob (o2n/portmenu.h) */
    NC_TEX_POSTED,      /* P3R fork (gpu_texinit_post): a texture the game's thread made (slot, host record,
                           image); queued for the service thread's bookkeeping: a[0] slot, a[1] storage size,
                           a[3] the game's return address; p[0] (the post entry's handles) the NvnTex */
};

/* --- virtual memory pools (nvn_vpool.c; service thread unless noted) ------ */

/* A mapping request with the physical pool as a slot (0: unmap). */
typedef struct {
    uint32_t pslot;
    int32_t storage_class;
    int64_t poff, voff;
    uint64_t size;
} NvnVmapReq;

/* The GPU range of virtual pool slot (pool_block for a virtual pool). */
uint32_t o2n_nvn_vpool_reserve(uint32_t slot);
/* nvnMemoryPoolMapVirtual: n requests, in order. */
uint32_t o2n_nvn_vmap(uint32_t slot, const NvnVmapReq *q, uint32_t n);
/* Pool slot is finalized: its own mappings and its pages in other pools are
   unmapped, its range freed. */
void o2n_nvn_vpool_destroy(uint32_t slot);
/* A texture's image at offset off of virtual pool slot; false if it cannot
   be made. */
bool o2n_nvn_vtex(DkImage *img, const DkImageLayout *l, uint32_t slot, uint64_t off);
/* Boot self-test verdicts (nvn_selftest.c): 0 not run, 1 works, 2 failed
   (the mechanism stays off), 3 being tested. */
extern uint8_t g_nvn_gb_test;   /* give-back (o2n/giveback.h), runs mapped at first use */
extern uint8_t g_nvn_ximg_test; /* image mappings of the runtime's own */
/* A depth texture in those that does not start on a 64 KiB page. */
extern uint8_t g_nvn_ximg_offpage;
/* The self-test: memory blocks are made without deko3d's image mappings. */
extern uint8_t g_nvn_force_noimage;
/* Game pools get plain deko3d blocks and image mappings of the runtime's
   own (nvn_vpool.c): when the self-test forces it, or once image mappings of
   the runtime's own passed it. */
bool o2n_nvn_own_images(void);
/* A pool's GPU memory blocks keep the CPU's caches (gpu_cached_pools,
   nvn_dk.c). */
bool o2n_nvn_pool_cpu_cached(uint32_t flags);

/* Image mappings of the runtime's own over a block that has no deko3d image
   mappings (nvn_vpool.c; service thread): block mb over [cpu, cpu + size) of
   a pool with these flags, NULL on failure (logged). An image at off in it
   (pitch: at pitch_gpu + off) is pointed at them. Destroyed before mb. */
struct NvnXImg;
struct NvnXImg *o2n_nvn_ximg_create(uint32_t slot, DkMemBlock mb, uint8_t *cpu, uint64_t size,
                                    uint32_t flags);
void o2n_nvn_ximg_destroy(struct NvnXImg *x);
const char *o2n_nvn_ximg_find(const struct NvnXImg *x, uint64_t addr, uint64_t *off, bool near);
/* Logs the page kind changes in depth mappings over GPU address addr's
   page, newest first (the GPU fault report). */
void o2n_nvn_kind_log(uint64_t addr);
/* Submits so far, all queues (nvn_dk.c). */
uint64_t o2n_nvn_submits_all(void);
/* Notes a GPU range that goes (a pool's block, slot; an image mapping of
   the runtime's, slot 0; any other deko3d block, UINT32_MAX from the wrap
   of dkMemBlockDestroy) for the GPU fault report (nvn_dk.c). Any thread. */
void o2n_nvn_gone_note(uint32_t slot, uint64_t gpu, uint64_t size);
/* Notes a GPU range the runtime maps (what: O2N_SPACE_*; slot: its pool,
   0 if none) for the GPU fault report's list of what was mapped and
   unmapped near the faulting address (nvn_dk.c). Any thread. */
enum { O2N_SPACE_BLOCK, O2N_SPACE_XGENERIC, O2N_SPACE_XDEPTH };
void o2n_nvn_space_note(uint32_t what, uint32_t slot, uint64_t gpu, uint64_t size);
bool o2n_nvn_ximg_tex(DkImage *img, const DkImageLayout *l, uint32_t slot, struct NvnXImg *x,
                      uint64_t pitch_gpu, uint64_t off);
/* gpu_compression (P3R fork): an image of a compressible layout at [off, off + size) of x's
   block gets a GPU mapping of its own pages with its page kind (the driver gives them
   compression tags); *cmap: that mapping, for o2n_nvn_ximg_cunmap. false: none made. */
bool o2n_nvn_ximg_ctex(DkImage *img, const DkImageLayout *l, uint32_t slot, struct NvnXImg *x,
                       uint64_t off, uint64_t *cmap);
/* Unmaps a mapping o2n_nvn_ximg_ctex made, once the GPU can no longer use it: after
   O2N_CMAP_DELAY presents (service thread; o2n_nvn_ximg_cunmap_due at each present). */
#define O2N_CMAP_DELAY 8u
void o2n_nvn_ximg_cunmap(uint64_t cmap);
void o2n_nvn_ximg_cunmap_due(void);
/* Maps the runs of virtual pool slot under [off, off + size) that wait for
   their first use (service thread). */
uint32_t o2n_nvn_vpool_ensure(uint32_t slot, uint64_t off, uint64_t size);
/* Bytes of [addr, addr + size) of a pool's memory not committed now: lazy
   memory never mapped, or given back (o2n/giveback.h). */
uint64_t o2n_nvn_uncommitted(uint64_t addr, uint64_t size);
/* The deko3d device is closed. */
void o2n_nvn_vpool_device_reset(void);
/* nvn_dk.c: makes lazily mapped memory of pool h real before the GPU maps it. */
uint32_t o2n_nvn_commit(NvnPoolHost *h, uint32_t slot, uint64_t addr, uint64_t size);
/* Mapped runs in all virtual pools (any thread reads it). */
extern uint32_t g_nvn_vp_runs;
/* The boot self-test's verdict on page mapping (launcher thread writes it
   before the game starts): 0 not tested (mapping is tried), 1 works, 2 does
   not (a virtual pool then gets memory only by aliasing a physical pool). */
extern uint8_t g_nvn_vp_mode;
/* Its verdict on giving a depth texture in a virtual pool its page kind
   (the pool's depth range): 0 not tested (it is done), 1 works, 2 does not
   (the texture keeps the kind of the game's mapping), 3 the self-test runs
   (a texture that cannot get its kind fails). */
extern uint8_t g_nvn_vp_rekind;

uint32_t o2n_nvn_service(void *call);
/* Service thread only: a guarded dkMemBlockCreate (NULL on a deko3d error),
   the count of deko3d errors so far, and the compute shader tests. */
DkMemBlock o2n_nvn_memblock(const DkMemBlockMaker *mm);
uint32_t o2n_nvn_dk_errors(void);
uint32_t o2n_nvn_cstest(DkDevice dev);
/* layers_only: only the layer probes the geometry shader fold needs
   (o2n_nvn_bench_layer_register_ok), no timing; for a boot without
   Diagnostics whose game folds draws (o2n_nvn_gs_fold_wanted). */
void o2n_nvn_bench(DkDevice dev, bool layers_only);
/* Whether gpu_gs_fold is on or alternate in this boot and the pack's
   shaders.gsfold holds at least one recipe. */
bool o2n_nvn_gs_fold_wanted(void);
/* Whether this boot's bench found that the layer register (0x573) puts
   plain draws into the layers it names, alone, next to Zcull and after it
   is put back (its layer probes); false when the probes did not run
   (Diagnostics off and gpu_gs_fold off) or a probe was wrong. Service
   thread. */
bool o2n_nvn_bench_layer_register_ok(void);
/* Present upscalers (nvn_upscale.c, o2n/upscale.h), service thread.
   o2n_up_wants: mode is on, the crop src is smaller than dst and the
   window texture's NVN format is one the passes read (and no set-up or
   self-check failed). o2n_up_present: records and submits the passes on
   the upscale queue, which first waits for *before; *done is signalled
   when the target holds the picture. False: nothing was submitted (the
   caller blits). The first call sets up the queue and runs the self-check.
   o2n_up_failed: a deko3d error in o2n_up_present; the blit from then on.
   o2n_up_fini: with the device. */
bool o2n_up_wants(uint32_t mode, O2nUpRect src, O2nUpRect dst, uint32_t nvn_format);
bool o2n_up_present(uint32_t mode, const DkFence *before, const DkImage *src,
                    uint32_t src_nvn_format, uint32_t tex_w, uint32_t tex_h, O2nUpRect crop,
                    const DkImage *target, uint32_t target_w, uint32_t target_h, O2nUpRect dst,
                    DkFence *done);

/* The view format that reads a window texture's bytes as they are: the
   plain form of an sRGB window format (NVN), None (the image's own) for
   any other. The console's display shows a window's bytes unconverted, so
   the present must not decode sRGB on the way (the 2D engine's copy and a
   sampler would). */
static inline DkImageFormat nvn_window_raw_format(uint32_t nvn_format)
{
    switch (nvn_format) {
    case 0x37:
        return DkImageFormat_RGBX8_Unorm;
    case 0x38:
        return DkImageFormat_RGBA8_Unorm;
    case 0x9B:
        return DkImageFormat_BGRX8_Unorm;
    case 0x9C:
        return DkImageFormat_BGRA8_Unorm;
    default:
        return DkImageFormat_None;
    }
}
void o2n_up_failed(void);
/* Scene upscaler (scene_upscale, nvn_dk.c scene_stretch) and FXAA
   (scene_fxaa: FXAA on the scene first, then the upscale, mode O2N_UP_NONE
   a bilinear pass), service thread. o2n_up_scene_ready: mode (with fxaa)
   can upscale into a w x h target of NVN format nvn_format (RGBA8 or its
   sRGB form); the first call sets up the queue and runs the self-check.
   o2n_up_scene: after *before, upscales the part of img (w x h) that
   viewport rectangle vr drew to all of img, and signals *done; false:
   nothing was submitted. */
bool o2n_up_scene_ready(uint32_t mode, bool fxaa, uint32_t nvn_format, uint32_t w, uint32_t h);
bool o2n_up_scene(uint32_t mode, bool fxaa, const DkFence *before, const DkImage *img,
                  uint32_t w, uint32_t h, O2nUpRect vr, DkFence *done);
/* The DLSS stand-in's upscale (scene_upscale, nvn_dk.c dlss_upscale) and
   FXAA (scene_fxaa: FXAA on the input first, then the upscale, mode
   O2N_UP_NONE a bilinear pass; at 1:1 FXAA alone), service thread.
   o2n_up_dlss_ready: mode (with fxaa) can upscale from NVN format
   in_format to out_format into an output of at most w x h (RGBA8 and its
   sRGB form to either, or RGBA16F and RG11B10F to either: linear light,
   through the tone map), with FXAA's result for an input of up to
   fx_w x fx_h (0: 1:1, none needed); the first call sets up the queue and
   runs the self-check, the first float one the float check. o2n_up_dlss:
   after *before, upscales the rectangle crop of in (in_w x in_h) onto the
   rectangle dst of out (out_w x out_h, no smaller than crop), both in
   memory coordinates (first row first), and signals *done; false: nothing
   was submitted. */
bool o2n_up_dlss_ready(uint32_t mode, bool fxaa, uint32_t in_format, uint32_t out_format,
                       uint32_t w, uint32_t h, uint32_t fx_w, uint32_t fx_h);
bool o2n_up_dlss(uint32_t mode, bool fxaa, const DkFence *before, const DkImage *in,
                 uint32_t in_format, uint32_t in_w, uint32_t in_h, O2nUpRect crop,
                 const DkImage *out, uint32_t out_format, uint32_t out_w, uint32_t out_h,
                 O2nUpRect dst, DkFence *done);
void o2n_up_fini(void);
/* The frame pacing summary's line on the upscales since the last one
   (none: no line), over its frames. Service thread. */
void o2n_up_window_log(uint64_t frames);
/* Fills an image layout from a texture record; false if deko3d cannot make it.
   Pure (deko3d's image code calls nothing): game threads use it. */
bool o2n_nvn_layout(const NvnTex *t, DkImageLayout *out);
/* The image of a texture with levels left out (NvnTex cut): its chain from
   level cut on, laid out as those levels lie in the whole chain. */
bool o2n_nvn_layout_cut(const NvnTex *t, DkImageLayout *out);
/* gpu_compression (P3R fork): whether t gets deko3d's compressible layout, and its layout
   without it (the fallback where a compressible mapping cannot be made). */
bool o2n_nvn_tex_compress(const NvnTex *t);
bool o2n_nvn_layout_plain(const NvnTex *t, DkImageLayout *out);
/* The Texture size setting (o2n_nvn_set_texture_size): 0 for full detail. */
uint32_t o2n_nvn_texture_size(void);
/* The boot self-test of textures with levels left out (nvn_selftest.c
   cut_test): 0 not run (no cuts), 1 passed, 2 failed (no cuts), 3 running
   (its own memory is cut, never given back). */
extern uint8_t g_nvn_cut_test;
/* Its pass in a pool the CPU may touch (data converted at init from the cut
   on): 1 passed; else such textures keep their full size. */
extern uint8_t g_nvn_cut_cpu_test;
/* Block size in pixels of an NVN format: 1x1 unless block-compressed. */
void o2n_nvn_block_size(uint32_t format, uint32_t *bw, uint32_t *bh);
/* Service thread, at each submit: converts the Switch 2 tiled data that
   arrived in CPU-inaccessible texture storage after nvnTextureInitialize
   (nvn.c). */
void o2n_nvn_nocpu_sweep(void);
/* Service thread, pool_block of a finalized pool after its GPU blocks are
   gone: its converted ranges go back to the Switch 2's order (nvn.c). */
void o2n_nvn_nocpu_pool_gone(uint32_t slot);
/* Whether the chunk at addr was given back (o2n/giveback.h; any thread,
   atomics only). */
bool o2n_nvn_gb_out(uint64_t addr);
/* The CPU address of a GPU address inside a pool that has a memory block, or
   NULL (nvn.c; any thread). */
const uint8_t *o2n_nvn_gpu_to_cpu(uint64_t gpu, uint64_t size);
/* The data finalized pools left (nvn_dk.c, o2n/giveback.h O2nGbKeep) and
   memory given back with its data (keyed shader code, and kept data a
   reclaim needed). Whether the service thread notes a pool's data when the
   pool is finalized (any thread): */
bool o2n_nvn_fin_drop_wanted(uint32_t flags, const void *mem, uint64_t size);
/* nvnMemoryPoolInitialize: counts and logs a pool made over such data still
   kept, over such data a reclaim gave back, or over memory given back with
   its data that nothing wrote since (game threads; atomics only). */
void o2n_nvn_drop_check(uint32_t slot, uint32_t flags, const void *mem, uint64_t size);
/* nvnTextureInitialize: bytes of the texture's storage at p that read zero
   now in chunks where a reclaim gave back the data a finalized pool left
   (game threads; atomics only). */
uint64_t o2n_nvn_lost_zero(const uint8_t *p, uint64_t size);
/* Whether keyed shader code at [addr, addr + size) was given back and not
   written since, and whether memory at addr may be given back with its data
   later (shader code, the levels a texture leaves out; game threads). */
bool o2n_nvn_code_gone(uint64_t addr, uint64_t size);
bool o2n_nvn_may_drop(uint64_t addr);
/* The shader key table: entries used, and inserts that found no room
   (nvn.c). */
void o2n_nvn_shader_cache_stats(uint32_t *used, uint32_t *full);
/* An image view from a texture slot and an NVN view (NULL: whole texture). */
bool o2n_nvn_view(uint32_t tex, const NvnView *v, DkImageView *out);

/* P3R fork, gpu_taau (nvn_taau.c): what the notes' temporal upscaler takes in place of a MainUpsampling dispatch.
   Views as the dispatch's texture pool registrations name them; the input view's size (InputViewSize, P[11].xy) and
   the output rectangle (OutputViewportRect, P[8]) from its TAA parameters; its uniform buffers 0 and 1 by address. */
typedef struct {
    DkImageView color, depth, velocity, exposure, stencil, history, out;
    uint32_t out_w, out_h;
    uint32_t in_w, in_h;
    uint32_t ox0, oy0, ox1, oy1;
    DkGpuAddr ubo[2];
    uint32_t ubo_size[2];
    bool fresh; /* the frame before did not run these passes: last frame's motion target is cleared first */
    uint32_t variant; /* gpu_taau = measure: 0 the passes, 1 the fetch-only ones, 2 pass 2 with one history read */
} O2nTaauIn;
/* Set up once (the self-check) and the targets made for a scene colour texture of tex_w x tex_h. False: the
   game's dispatch stays. Service thread. */
bool o2n_taau_ready(uint32_t tex_w, uint32_t tex_h);
/* The GPU address where the game's queue timestamps its pause before the split (16 bytes on: its resume after),
   in the slice the next o2n_taau_run uses; 0: not set up. Service thread. */
DkGpuAddr o2n_taau_begin(void);
/* Both passes on the module's queue after fence before; done is signalled after them. False: nothing ran. */
bool o2n_taau_run(const DkFence *before, const O2nTaauIn *in, DkFence *done);
/* The frame pacing summary's line: frames in the window, dispatches that kept the game's own. */
void o2n_taau_window_log(uint64_t frames, uint64_t kept, const char *mode);
/* P3R fork, gpu_taau v3 (notes/upscaler/v3-after-tonemap.md): the notes' upscaler after the tone mapper, at
   FUpscalePS's draw, in display values. view: the game's View buffer of the main view (binding 0); color: the tone
   mapper's output (FUpscalePS's input); depth, velocity, stencil: what the game's TAA dispatch was given; out: the
   draw's target. Pass 1 runs over (0, 0, in_w, in_h) of the module's input-sized targets, pass 2 over the output
   rectangle. fresh: no usable history (the first frame, a camera cut, the frame before did not run these passes). */
typedef struct {
    DkGpuAddr view;
    uint32_t view_size;
    DkImageView color, depth, velocity, stencil, out;
    uint32_t in_w, in_h, out_w, out_h;
    uint32_t ox0, oy0, ox1, oy1;
    bool fresh;
    bool sharp; /* gpu_taau3_sharp: pass 2 with the notes' built-in sharpening (out3/pass2_sharp) */
    bool lock;  /* gpu_taau3_lock: the thin-line lock pair (out3/pass1_lock + pass2_lock, sharpening included):
                   o_max's alpha marks ridges, the history's alpha counts frames (both RGB10A2, alpha written) */
    bool edge;  /* gpu_taau3_lock = edge: the notes' edge pair instead (out3/pass1_edge + pass2_edge, the lock
                   included): o_min's alpha also marks background pixels that took a nearer surface's motion */
    bool slim;  /* P3R fork (sf72), gpu_taau3_lock = slim: the edge pair with less memory (out3/pass1_slim +
                   pass2_slim): one RG16F motion target, the depth in two R16F targets in turn (edge is set too) */
    uint32_t in_x, in_y;  /* (sf121) the view's first texel in the colour texture (VIEW[129].xy) */
    uint32_t color_fmt;   /* (sf121) the colour's DkImageFormat (0: not known) */
    uint32_t col_w, col_h; /* (sf230) the colour texture's size */
    /* P3R fork (sf163), gpu_framegen: jitter VIEW[152].zw (known when jit_ok); fg (sf196): how many pictures to draw between the last
       frame's and this one, evenly apart in time, into made, right after the passes (only with slim, usable history,
       o2n_taau3_fg_ready). */
    float jit[2];
    bool jit_ok;
    float c2p[16]; /* (sf211) VIEW[122..125], this picture's clip space to the last one's, columns, when c2p_ok */
    bool c2p_ok;
    bool marks; /* (sf214) this frame's draws marked what fades or has no depth (o2n_taau3_fade_mark) */
    bool fades; /* (sf222) something fades */
    bool somebody; /* (sf369) ... and it is not walls alone */
    uint32_t fg;
    DkImageView made[NVN_FG_MADE];
    float num[12]; /* (sf346) gpu_own_lean: the view's numbers as the passes read them (ownlean.h ow_view), when num_ok */
    bool num_ok;
    uint32_t lean; /* (sf346) its switch as this run found it, once for both passes: a test throws it at any moment, and num is only asked for when it is not 0 */
    bool ahead; /* (sf275) a picture ahead of time may be made of this one: it is written twice, the interface's layer emptied, and the depth and the motion get their marks in their last bits */
} O2nTaau3In;
/* P3R fork (sf275), pictures ahead of time (nvn_taau.c; notes/framegen/ahead). Service thread. ready: all is set up. layer: the interface over black, a colour target next to the picture's own from the upscaler's passes to the frame's end; false: the last
   run left none. run: one picture made of the last run's, on a queue of its own before the game's, after the fences given; done is signalled after it. out: the target; ahead: the picture's clip space to the made one's
   (four rows, a point times them); own: how many of its last frame's ways what moves by itself goes on. */
typedef struct {
    DkImageView out;
    float ahead[16];
    float own;
    float body; /* (sf353) and how many of the mean way of the whole of whoever it is */
    DkFence *wait[3];
    uint32_t waits;
    bool covered; /* (sf346) the frame that has begun has a view no smaller than this one's */
    const struct O2nPeople *who; /* (sf368) whoever is drawn once more over the picture; NULL: nobody is */
    DkCmdBuf cb; /* (7.32) the game's own list: the picture goes into it and the caller hands it over, done is no fence before that; NULL: a list of its own on a queue of its own */
} O2nAheadIn;
/* (sf368) People drawn once more (people.h, nvn_taau.c; notes/framegen/people). jit: the jitter in the vertices that the game's velocity pass leaves, NDC: this frame's, the last one's (VIEW[126]); near_: the z of clip space, one number for all. */
typedef struct O2nPeople {
    float jit[4];
    float near_;
    uint32_t n; /* draws */
    uint32_t shades;     /* (7.32) of those who go somewhere the nearest eight, for their shadows: */
    float shade[8][8];   /* where each stands, and by how much they have gone since the pose they are shown in: clip space without the jitter, x, y, w each */
    float unit[2];       /* a unit of the view in one of clip space, across and up */
    bool keep;           /* (7.32) the frame's own picture stays as the upscaler left it: only what the pictures made of it will need is worked out */
    float light;         /* (7.32) what changes on the spot, a shadow, a flame, is so much of its last way back in the frame's own picture: half way, where the next picture has it as the frame does. People may be where the frame has them: then a shadow is a refresh late, evenly */
    bool next;           /* (7.32) a made picture: the list is the next frame's, everybody in it is between that frame's pose and this one's; jit, near_: that frame's */
    float to[16], on[16]; /* ... that frame's clip space to the made picture's, and this frame's to that one's; four rows, a point times them */
} O2nPeople;
/* (7.32) The next frame's materials, for a made picture's side (notes/framegen/people/people_next.glsl): its base colour and its depth as the game has just drawn them, in the list the picture goes into. tex: 1 / the targets' size; view: its view in texels, its jitter in texels; back: its clip space to the newest
   picture's. For the pictures made from here on; NULL: there is none. */
typedef struct {
    DkImageView colour, depth, lit; /* lit: what its surfaces shine by themselves, and the light from all round */
    float tex[2], view[4], back[16];
    DkImageView tone, expo; /* the game's table from light to the screen's colour; the texel with its exposure; by: what the scene's light is taken times for the table, r, g, b, and 1: there is one; 2: and the exposure is in expo */
    float by[4];
} O2nNext;
/* (7.32) What the game lays over its whole picture and that hangs on the place on the screen (nvn_dk.c, rims_seen; notes/framegen/people/rims.glsl). u, v: the place, 0 to 1. */
typedef struct {
    float k;                           /* the light times (1 + k r^2)^-2, r from the middle, half the picture's width is 1; 0: nothing */
    float dark, q, sharp;              /* the dark hour: the colour times 1 - dark E(u, v); how far its haze reaches, how sharply it begins (people_rims.glsl) */
    float glow[3];                     /* ... the haze's own light, added */
    float cloud[3], scale, scroll;     /* ... and what it does to a colour: clouds of a picture of the game's, laid over twice, that go by */
    DkImageView clouds;
    bool hour, hazed;
    float left[3], across[3], down[3]; /* a gradient on top: left + across u (1 - v) + down v */
    bool grad;
} O2nRims;
extern O2nRims g_o2n_rims; /* of the newest picture of the game's; service thread */
void o2n_fga_next(const O2nNext *n);
extern volatile uint32_t g_o2n_pe_on;
bool o2n_people_ready(void);
uint32_t o2n_people_layers(void); /* 1: somebody is all there, 2: somebody fades before the camera */
void o2n_people_at(float own, float body); /* (sf460) where between their last two poses the next picture has them, 0 to -1; (sf469) their poses, and how much farther the whole of them is */
bool o2n_people_ere(float jit[4], float step[2], const float **clip); /* (sf469) the last frame's list: the jitter in its numbers, the refreshes this frame's way took for each of that one's and its share of both, and the newest camera's projection; false: there is none */
bool o2n_people_pale(void); /* (sf487) somebody of whom less than half is there is in the list */
void o2n_people_send(DkCmdBuf cb, volatile uint8_t *cpu, DkGpuAddr gpu, float body, uint32_t layers); /* the list, whatever queue cb is for; cpu, gpu: 64 blocks of 256 bytes */
void o2n_people_next(bool on); /* (7.32) from here on all of these speak of the next frame's list, and of whoever was in the last one alone */
bool o2n_fga_ready(void);
bool o2n_fga_layer(DkImageView *v, uint32_t white);
bool o2n_fga_run(const O2nAheadIn *in, DkFence *done);
void o2n_fga_settle(void); /* (sf584) */
uint64_t o2n_fga_within(uint64_t from, uint64_t to); /* (sf473) how much of the card's time between two of its time stamps went into pictures ahead of time */
uint32_t o2n_fga_costs(void);                         /* ... what one of them takes, us; 0: none is made */
uint32_t o2n_fga_costs_still(void);                   /* (sf500) ... while the camera stands */
bool o2n_fga_own(DkCmdBuf cb, const O2nTaau3In *in, float own, float body, const struct O2nPeople *who); /* (sf352) into the game's list, behind the upscaler's passes: people between two poses in the frame's own picture */
/* P3R fork (sf163): gpu_framegen's shaders and target are there and the last run left what they need. Service thread. */
bool o2n_taau3_fg_ready(void);
/* The made pictures' GPU time since the last call, hundredths of a millisecond each, and how many were timed. */
uint32_t o2n_taau3_fg_time(uint32_t *n);
bool o2n_taau3_ready(uint32_t tex_w, uint32_t tex_h, uint32_t out_w, uint32_t out_h);
bool o2n_taau3_takes(uint32_t tex_w, uint32_t tex_h); /* P3R fork (sf160) */
/* P3R fork (sf70): v3's set-up and targets made ahead at the device's start, for the output's size w x h. */
bool o2n_taau3_reserve(uint32_t w, uint32_t h);
/* P3R fork (sf72): gpu_taau3_lock = slim, at boot: the targets v3 makes are slim's. */
void o2n_taau3_set_slim(bool on);
/* P3R fork (sf121): gpu_taau3_defade (0 off, 1 on, 2 loaded but off: the test switches g_o2n_defade_on; 3 auto, sf122).
   Boot. */
void o2n_taau3_set_defade(uint32_t mode);
/* (sf164) suncache.c: the graphics service thread, each present. A block of CPU-cached memory for a diagnosis, one at a time. */
void o2n_suncache_tick(uint32_t present);
/* (sf165) its counts, a line of the frame pacing window. */
void o2n_suncache_window_log(uint32_t frames);
/* (sf165) nvn_sun.c: gpu_sun_cache's stores and passes (o2n/suncache.h). The set-up once a device, on the graphics service
   thread; the passes into the game's list between nvn_dk.c's own_begin and own_end, the cascade's target and viewport bound;
   map: the sun's map as a texture. */
struct SunPlan;
bool o2n_sun_setup(void);
void o2n_sun_device_gone(void);
/* (sf171) nvn_post.c: gpu_box_blur's two passes. src and sampler: the game's picture as its shader reads it; out: its target; w, h:
   the picture's size; x0 .. y1: what is drawn; rows0 .. rows1: the rows the second pass reads; num: the shaders' uniform block
   (STEP, SIZE, VIEW, PIX, EDGE; notes/box_blur/console); even: the reach is a share of the view, not of the buffer. Between
   nvn_dk.c's own_begin and own_end; false: nothing was recorded. */
typedef struct {
    DkImageView src, out;
    uint32_t sampler[8];
    uint32_t w, h, x0, y0, x1, y1, rows0, rows1;
    float num[5][4];
    bool even;
} O2nBoxIn;
bool o2n_box_record(DkCmdBuf cb, const O2nBoxIn *in);
/* (sf187) nvn_post.c: gpu_menu_blur's two passes. src: the picture the game's shader reads, whole and as large as out, its target (w, h);
   reach: how many texels off the farthest read is; rows: the game's numbers; colour: the quad's. Between nvn_dk.c's own_begin and
   own_end; false: nothing was recorded. */
typedef struct {
    DkImageView src, out;
    uint32_t w, h, reach;
    float rows[5][4];
    float colour[4];
} O2nVeilIn;
bool o2n_veil_record(DkCmdBuf cb, const O2nVeilIn *in);
/* (sf528) nvn_menu.c: gpu_menu_lean's pass. water: the picture of the world, bent, and where the water goes; last: the last frame's water, and where this one is kept; glow1, glow2: the two glows, and glow1 is where the last water goes, by the
   blending `under`; vs: the game's vertex shader; vb, vsu, fsu, count: the vertices and the numbers of the two draws whose colours go from top to bottom; num: mback_fsh.glsl. Between nvn_dk.c's own_begin and own_end; false: nothing was
   recorded. */
typedef struct {
    DkImageView water, glow1, glow2, last;
    const DkShader *vs;
    DkBufExtents vb[2], vsu[2], fsu[2];
    uint32_t count[2];
    DkBlendState under;
    uint32_t w, h;
    float num[5][4];
} O2nMenuBackIn;
bool o2n_menu_back_can(uint32_t w, uint32_t h);
bool o2n_menu_back_record(DkCmdBuf cb, const O2nMenuBackIn *in);
bool o2n_menu_ripples(uint32_t w, uint32_t h, DkImageView *v); /* the picture of the water's light, made at its first use */
void o2n_menu_device_gone(void);
/* (sf242) nvn_taau.c: the glow's steady source (notes/upscaler/glow). level: the game's half-sized picture of the scene, just drawn, of which w x h are this
   frame's; tw, th its texture's size; depth, velocity, view: what the game's TAA dispatch was given; fresh: no use for the last frame's. Between nvn_dk.c's own_begin
   and own_end; false: nothing was recorded. */
typedef struct {
    DkImageView level, depth, velocity;
    uint32_t w, h, tw, th;
    DkGpuAddr view;
    uint32_t view_size;
    bool fresh;
} O2nGlowIn;
bool o2n_glow_record(DkCmdBuf cb, const O2nGlowIn *in);
void o2n_box_device_gone(void);
/* (sf192) screentime.c, screen_meter. wants: it is on and its threads run. present: a frame's pictures go to window w; clock: the
   engine's step and real time, s (NULL: not known); done passes when the GPU is through with it; pace_no: o2n_pace_present's. */
bool o2n_st_wants(void);
void o2n_st_present(struct NWindow *w, uint32_t present, const float *clock, uint32_t pictures, const DkFence *done, uint32_t pace_no);
/* (sf171) nvn_taau.c: an RGBA16_Unorm image of w x h over memory gpu_taau3 has for its own passes, free from the end of its run to
   its next one. False: there is none. */
bool o2n_taau3_spare(DkImage *img, uint32_t *w, uint32_t *h);
void o2n_sun_put(DkCmdBuf cb, const struct SunPlan *p);
void o2n_sun_get(DkCmdBuf cb, const struct SunPlan *p, const DkImageView *map); /* map NULL (sf446): from the runtime's own */
void o2n_sun_room(DkCmdBuf cb, const struct SunPlan *p, const DkViewport *vp, bool first); /* (sf446) the runtime's own map is the target of the draws to come */
void o2n_sun_check(DkCmdBuf cb, const struct SunPlan *p, const DkImageView *map, uint32_t kind);
void o2n_sun_count(DkCmdBuf cb, const struct SunPlan *p, bool end); /* (sf167) gpu_sun_cull's check */
void o2n_sun_ask(DkCmdBuf cb, const DkImageView v[4], DkBufExtents view, DkBufExtents light, uint32_t w, uint32_t h, DkGpuAddr rep); /* (sf311) gpu_sun_ask */
void o2n_sun_cells_lost(void);
bool o2n_suncull_wanted(void); /* (sf167) suncache.c: gpu_sun_cull's wrap is in place */
void o2n_sun_tick(void);
void o2n_nvn_shader_coming(uint64_t key); /* (sf454) any thread of the game: this shader will be drawn with */
void o2n_sun_window_log(void);
void *o2n_nvn_diag_block(uint32_t bytes);
void o2n_nvn_diag_block_free(void);
void o2n_taau3_set_framegen(uint32_t mode); /* P3R fork (sf163): gpu_framegen, at boot */
void o2n_taau3_set_plate(uint32_t mode);    /* (sf278) gpu_plate */
/* (sf294) gpu_own_compression: its bits; and a picture the GPU has packed is laid out plainly again by what q does next (deko3d's own, which it calls when it presents one itself). */
extern volatile uint32_t g_o2n_own_comp;
extern volatile uint32_t g_o2n_ow_on; /* (sf346) gpu_own_lean's switch */
#define OWN_COMP_UI 1u
#define OWN_COMP_TAAU 2u
#define OWN_COMP_PLATE 4u
#define OWN_COMP_WINDOW 8u
void _ZN2dk6detail5Queue17decompressSurfaceEPKNS0_5ImageE(DkQueue q, const DkImage *img);
#define o2n_dk_unpack(q, img) _ZN2dk6detail5Queue17decompressSurfaceEPKNS0_5ImageE(q, img)
extern volatile uint32_t g_o2n_defade_on;
/* P3R fork (sf132): gpu_rec_mirror (nvn.c): the mode (0 off, 1 on, 2 alternate), whether command memory given now
   goes to mirrors (the service thread flips it for alternate), and the mirrors made (game threads, atomics). */
extern uint32_t g_o2n_rec_mirror_mode;
extern volatile uint32_t g_o2n_rec_mirror_on;
extern uint64_t g_o2n_rec_mirror_bytes;
extern uint32_t g_o2n_rec_mirror_pools, g_o2n_rec_mirror_refused;
/* P3R fork (sf122): for gpu_taau3_defade = auto, whether this frame's depth prepass or one of the 3 frames before had a
   draw with the fade pattern (or one whose fade could not be read); true when gpu_dither_skip is off and the fade is
   not read at all. Service thread (nvn_dk.c). */
bool o2n_nvn_fade_recent(void);
/* P3R fork (sf75): the deko3d device closes: everything the upscalers made on it goes (nvn_taau.c). */
void o2n_taau3_device_gone(void);
/* P3R fork (sf74): gpu_bench = fp16 (nvn_bench.c): FFMA against HFMA2, once, logged. */
void o2n_nvn_bench_fp16(DkDevice dev);
bool o2n_taau3_run(const DkFence *before, const O2nTaau3In *in, DkFence *done);
/* P3R fork (sf214): gpu_taau3_defade = exact (nvn_taau.c). */
bool o2n_taau3_fade_mark(DkCmdBuf cb, bool first, const DkScissor *sc, uint32_t w, uint32_t h);
extern volatile uint32_t g_o2n_fade_exact, g_o2n_fade_n[5];
const DkImage *o2n_taau3_fade_image(uint32_t w, uint32_t h);
/* P3R fork (sf162): the same passes recorded into the game's own list cb; the caller puts the game's graphics state back. */
bool o2n_taau3_record(DkCmdBuf cb, const O2nTaau3In *in);
/* P3R fork (sf87), gpu_taau4: the notes' learned upscaler in v3's place (nvn_taau.c; its passes and tables from
   the card's <game dir>/upscaler/v4_*). The same input as v3's; slim, lock, edge and sharp are v3's own. */
bool o2n_taau4_ready(uint32_t tex_w, uint32_t tex_h, uint32_t out_w, uint32_t out_h);
bool o2n_taau4_reserve(uint32_t w, uint32_t h);
void o2n_taau4_use_v5(void); /* (sf92) gpu_taau4 = v5: the fifth version's passes (BINDINGS5.md); boot */
bool o2n_taau4_run(const DkFence *before, const O2nTaau3In *in, DkFence *done);

