#include "o2n/saves.h"
#include "o2n/addons.h"
#include "o2n/boot.h"
#include "o2n/refresh.h"
#include "o2n/animfast.h"
#include "o2n/bindfast.h"
#include "o2n/animwork.h"
#include "o2n/gamefast.h"
#include "o2n/resrule.h"
#include "o2n/menuhold.h"
#include "o2n/rtchain.h"
#include "o2n/pagecache.h"
#include "o2n/texpool.h"
#include "o2n/zcull.h"

#include <switch.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <unistd.h>
#include <sys/stat.h>

#include "o2n/arena.h"
#include "o2n/commit.h"
#include "o2n/commit_boot.h"
#include "o2n/cpuprof.h"
#include "o2n/diagfile.h"
#include "o2n/fpsblock.h"
#include "o2n/reclaim.h"
#include "o2n/dump.h"
#include "o2n/gate.h"
#include "o2n/gamelog.h"
#include "o2n/gfx.h"
#include "o2n/hook.h"
#include "o2n/zerofill.h"
#include "o2n/ipc.h"
#include "o2n/layout.h"
#include "o2n/loader.h"
#include "o2n/lockspin.h"
#include "o2n/nvn_cmd.h"
#include "o2n/nvn_fmt.h"
#include "o2n/log.h"
#include "o2n/cheats.h"
#include "o2n/own.h"
#include "o2n/objects.h"
#include "o2n/mods.h"
#include "o2n/movie.h"
#include "o2n/vdec.h"
#include "o2n/npdm.h"
#include "o2n/prefix.h"
#include "o2n/nso.h"
#include "o2n/rewrite.h"
#include "o2n/s2only.h"
#include "o2n/nro.h"
#include "o2n/pgate.h"
#include "o2n/upscale.h"
#include "o2n/romfs_io.h"
#include "o2n/title.h"
#include "o2n/portmenu.h"
#include "o2n/stall.h"
#include "o2n/util.h"
#include "o2n/version.h"
#include "o2n/latedata.h" /* P3R fork (sf192) */
#include "o2n/pacing.h"   /* (sf194) */
#include "o2n/posefix.h"  /* (sf223) */
#include "o2n/gccalm.h"   /* (sf245) */
#include "o2n/camstep.h"  /* (sf261) */
#include "o2n/puts.h"
#include "o2n/soundpack.h"
#include "o2n/stubs.h"
#include "o2n/unpack.h"
#include "o2n/loadfast.h"
#include "o2n/films.h"
#include "o2n/sounds.h"
#include "o2n/tint.h"
#include "o2n/rtpool.h" /* (sf271) */
#include "o2n/navwork.h"  /* (sf252) */
#include "o2n/screentime.h"

/* The log names the runtime's build by its linker build ID (the module ID
   of its NSO), not by a commit: no git name in the runtime, so a commit that
   leaves its code alone leaves its bytes alone, and the desktop app asks for
   no title rebuild. app/Makefile lists each build ID with its commit in
   private/runtime-builds.txt. switch.ld puts the GNU build-id note last in
   rodata, before the page-aligned __relro_start (make check-build checks
   this). */
extern const u8 __relro_start[] __attribute__((visibility("hidden")));

#define BUILD_ID_SHOWN 8 /* bytes of the 20 in the log */

static void own_build_id(char *hex, size_t hexsz)
{
    static const u8 head[16] = { 4, 0, 0, 0, 20, 0, 0, 0, 3, 0, 0, 0, 'G', 'N', 'U', 0 };
    static const char digits[] = "0123456789abcdef";
    // As a number: the search reads before the symbol, in the rodata.
    uintptr_t end = (uintptr_t)__relro_start;
    o2n_snprintf(hex, hexsz, "unknown");
    for (uintptr_t at = end - 36; at >= end - 0x1000 - 36; at -= 4) {
        const u8 *p = (const u8 *)at;
        size_t k = 0;
        while (k < sizeof(head) && p[k] == head[k]) {
            k++;
        }
        if (k == sizeof(head) && hexsz > 2 * BUILD_ID_SHOWN) {
            for (k = 0; k < BUILD_ID_SHOWN; k++) {
                hex[2 * k]     = digits[p[16 + k] >> 4];
                hex[2 * k + 1] = digits[p[16 + k] & 15];
            }
            hex[2 * BUILD_ID_SHOWN] = 0;
            return;
        }
    }
}

#define STACK_GUARD 0x4000
#define CODE_GUARD 0x10000

/* P3R fork (sf257): a free place for size bytes of code that lies in its 2 MiB as src does, so that the kernel can map it in blocks of 2 MiB (their physical
   memory is the heap's, which is made of such blocks). libnx picks any page: in 15 starts of 16 the game's 160 MB of code and constants were mapped page by
   page, 4 KiB each, more of them than the processor's TLB can hold many times over. */
static uint64_t find_code(uint64_t size, uint64_t src, bool small)
{
    const uint64_t big = O2N_HEAP_ALIGN;
    const uint64_t at = (uint64_t)(uintptr_t)virtmemFindCodeMemory(size + big, CODE_GUARD);
    /* small: one page past where it would fit, not even 64 KiB together (for tests, code_blocks = off). */
    return at ? at + ((src - at + (small ? 0x1000u : 0u)) & (big - 1u)) : (uint64_t)(uintptr_t)virtmemFindCodeMemory(size, CODE_GUARD);
}
#define SUPERVISOR_PRIORITY 24
#define STATUS_EVERY_NS 5000000000ULL

/* Where the profile's patches find code: the boot modules (g_b.lay at
   g_b.dst) and the code cave. */
typedef struct {
    uint64_t cave_addr;
    uint32_t cave_bytes;
} BootText;

typedef struct {
    O2nDump dump;
    O2nNpdm npdm;
    O2nArenaLayout lay;
    O2nRewriteOptions opt;
    uint64_t src, dst;
    uint64_t stack_src, stack_dst, stack_size;
    uint64_t extra;
    uint64_t record; /* video recording buffer (O2N_VIDEO_CAPTURE_BYTES), 0 if none */
    uint64_t cave, cave_size; /* the profile's code cave (o2n/patch.h), 0 if none */
    BootText text;
    /* Profile patches of modules loaded at run time (ldr:ro applies them). */
    const O2nPatch *nro_patches;
    uint32_t nro_patch_count;
    bool heap, code_mapped, stack_mapped;
    bool sounds; /* (7.32) mods may play theirs */
} Boot;

static Boot g_b;
/* a57fix manifests, by layout index (o2n/prefix.h). */
static O2nPrefix g_prefix[O2N_MAX_MODULES];
/* The probe veneers' entries: game.ini's probes, then its present gate at
   g_gate_slot, its scene GPU time hook at g_load_slot and its frame steps
   hook at g_steps_slot (O2N_PROBE_SLOTS: none). */
static O2nPatch g_probes[O2N_PROBE_SLOTS];
static uint32_t g_probe_n, g_gate_slot = O2N_PROBE_SLOTS, g_load_slot = O2N_PROBE_SLOTS;
static uint32_t g_steps_slot = O2N_PROBE_SLOTS;
/* Runtime address of the SDK's vibration "Nx compatible" flag, 0 if none. */
static uint64_t g_vib_flag;
static uint64_t g_gc_fn[2], g_gc_base, g_gc_time; /* (sf245) collect_calm: the engine's functions, the module; its time between two, 0 once handed over */
static O2nGameBoot g_game_boot;

static const char *const k_stop_names[] = {"none",       "exit",    "break",
                                           "crash",      "bad svc", "returned",
                                           "retry loop", "unimplemented", "out of memory",
                                           "GPU driver out of memory"};

static uint8_t *read_file(const char *path, size_t *len, size_t limit)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return NULL;
    }
    /* One read: buffered, newlib reads the file a KiB per file system
       request (nvn_dk.c open_unbuffered). */
    setvbuf(f, NULL, _IONBF, 0);
    struct stat sb;
    if (fstat(fileno(f), &sb) != 0 || sb.st_size <= 0) {
        fclose(f);
        return NULL;
    }
    size_t want = (size_t)sb.st_size;
    if (limit && want > limit) {
        want = limit;
    }
    uint8_t *buf = malloc(want);
    if (buf && fread(buf, 1, want, f) != want) {
        free(buf);
        buf = NULL;
    }
    fclose(f);
    *len = (size_t)sb.st_size; /* full size, even when only a prefix was read */
    return buf;
}

static void cleanup(void)
{
    uint32_t rc;
    if (g_b.stack_mapped) {
        rc = svcUnmapMemory((void *)(uintptr_t)g_b.stack_dst, (void *)(uintptr_t)g_b.stack_src,
                            g_b.stack_size);
        if (R_FAILED(rc)) {
            O2N_ERR("cleanup: unmap stack: 0x%x", rc);
            g_b.heap = false;
        }
        g_b.stack_mapped = false;
    }
    if (g_b.code_mapped) {
        for (uint32_t m = 0; m < g_b.lay.count; m++) {
            const O2nModuleLayout *ml = &g_b.lay.mod[m];
            rc = o2n_loader_unmap_module(g_b.dst + ml->offset, g_b.src + ml->offset, &ml->hdr,
                                         ml->size);
            if (R_FAILED(rc)) {
                O2N_ERR("cleanup: unmap %s: 0x%x", ml->name, rc);
                g_b.heap = false;
            }
        }
        uint32_t self_rc;
        Handle self = o2n_loader_self(&self_rc);
        rc = svcUnmapProcessCodeMemory(self, g_b.dst + g_b.lay.patch_offset,
                                       g_b.src + g_b.lay.patch_offset, g_b.lay.patch_size);
        if (R_FAILED(rc)) {
            O2N_ERR("cleanup: unmap patch area: 0x%x", rc);
            g_b.heap = false;
        }
        g_b.code_mapped = false;
    }
    if (g_b.heap) {
        rc = o2n_heap_set_extra(0, NULL);
        if (R_FAILED(rc)) {
            O2N_ERR("cleanup: shrink heap: 0x%x", rc);
        }
        g_b.heap = false;
    }
    o2n_gate_reset();
}

/* One game.ini entry hook (game_log, probe) at g's module offset, as veneer
   `index` to target: the module must exist, the offset be in its text and
   the word there (as rewritten) be g's. Returns 0, or -1 with err set. */
/* The runtime address of a module's text, or of the profile's code cave
   (cave_addr), and its size in bytes; 0 if there is no such module. */
static uint64_t module_text(const char *name, uint64_t cave_addr, uint32_t cave_bytes,
                            uint32_t *size)
{
    if (strcmp(name, O2N_PATCH_CAVE) == 0) {
        if (size) {
            *size = cave_addr ? cave_bytes : 0;
        }
        return cave_addr;
    }
    for (uint32_t m = 0; m < g_b.lay.count; m++) {
        const O2nModuleLayout *ml = &g_b.lay.mod[m];
        if (strcmp(ml->name, name) == 0) {
            if (size) {
                *size = ml->hdr.seg[0].size;
            }
            return g_b.dst + ml->offset;
        }
    }
    return 0;
}

static uint64_t boot_text(void *ctx, const char *name, uint32_t *size)
{
    const BootText *bt = ctx;
    return module_text(name, bt->cave_addr, bt->cave_bytes, size);
}

/* Profile patch words a probe sits on (patch_under): written into the image
   before the probe, so its veneer runs the patched instruction, and left out
   when the profile's patches are applied (drop_prewritten). */
#define PREWRITTEN_MAX 4
static const O2nPatch *g_prewritten[PREWRITTEN_MAX];
static uint32_t g_nprewritten;

/* The profile patch, always on and not a branch, that turns the word have at
   g's place into the word g names (a present gate needs a register the game
   does not hold there: one title's gate stores a bit its patches take out
   of a word). NULL when there is none. */
static const O2nPatch *patch_under(const O2nGameInfo *gi, const O2nPatch *g, uint32_t have)
{
    for (uint32_t i = 0; gi && i < gi->patch_count; i++) {
        const O2nPatch *p = &gi->patch[i];
        if (!p->option && !p->branch && p->offset == g->offset && p->old_word == have &&
            p->new_word == g->old_word && strcmp(p->module, g->module) == 0) {
            return p;
        }
    }
    return NULL;
}

/* Leaves the patches written for probes (g_prewritten) out of use. */
static uint32_t drop_prewritten(O2nPatch *use, uint32_t n)
{
    uint32_t k = 0;
    for (uint32_t i = 0; i < n; i++) {
        bool done = false;
        for (uint32_t j = 0; j < g_nprewritten; j++) {
            const O2nPatch *p = g_prewritten[j];
            done |= use[i].offset == p->offset && use[i].old_word == p->old_word &&
                    use[i].new_word == p->new_word && strcmp(use[i].module, p->module) == 0;
        }
        if (!done) {
            use[k++] = use[i];
        }
    }
    return k;
}

static int install_at_entry(const char *what, const O2nPatch *g, uint32_t index, uint64_t target,
                            bool probe, const O2nGameInfo *gi, O2nRewriteTarget *t, char *err,
                            size_t errsz)
{
    const O2nModuleLayout *ml = NULL;
    for (uint32_t m = 0; m < g_b.lay.count; m++) {
        if (strcmp(g_b.lay.mod[m].name, g->module) == 0) {
            ml = &g_b.lay.mod[m];
        }
    }
    if (!ml) {
        o2n_snprintf(err, errsz, "%s %s+0x%x: the game has no module %s", what, g->module,
                     g->offset, g->module);
        return -1;
    }
    uint8_t *img = (uint8_t *)(uintptr_t)(g_b.src + ml->offset);
    uint64_t text = ml->hdr.seg[0].size;
    if (g->offset >= text) {
        o2n_snprintf(err, errsz, "%s %s+0x%x: not in its text", what, g->module, g->offset);
        return -1;
    }
    uint32_t have = o2n_rd32(img + g->offset);
    if (have != g->old_word) {
        const O2nPatch *p = probe ? patch_under(gi, g, have) : NULL;
        if (!p || g_nprewritten == PREWRITTEN_MAX) {
            o2n_snprintf(err, errsz, "%s %s+0x%x: the word there is 0x%08x, not 0x%08x", what,
                         g->module, g->offset, have, g->old_word);
            return -1;
        }
        o2n_wr32(img + g->offset, p->new_word);
        g_prewritten[g_nprewritten++] = p;
        O2N_INFO("%s %s+0x%x: on the word of the profile's patch (0x%08x -> 0x%08x), written "
                 "first",
                 what, g->module, g->offset, p->old_word, p->new_word);
    }
    char why[112];
    bool ok = probe ? o2n_hook_install_probe_at(img, text, g_b.dst + ml->offset, t, g->offset,
                                                index, target, why, sizeof(why))
                    : o2n_hook_install_at(img, text, g_b.dst + ml->offset, t, g->offset, index,
                                          target, why, sizeof(why));
    if (!ok) {
        o2n_snprintf(err, errsz, "%s %s+0x%x: %s", what, g->module, g->offset, why);
        return -1;
    }
    return 0;
}

/* The movie decoder's hooks (movie.c), installed only when every
   movie::Decoder method and every SDK function it calls is found: the game
   must never mix the SDK's decoder with the runtime's. Returns the number
   installed, 0 when the game has no movie decoder (or not all of it), -1
   with err set when a patch failed. */
static int install_movie(O2nRewriteTarget *t, char *err, size_t errsz)
{
    uint32_t found = 0;
    const char *missing = NULL;
    for (uint32_t i = 0; i < g_o2n_movie_hook_count; i++) {
        bool any = false;
        for (uint32_t m = 0; m < g_b.lay.count && !any; m++) {
            const O2nModuleLayout *ml = &g_b.lay.mod[m];
            any = o2n_hook_find((const uint8_t *)(uintptr_t)(g_b.src + ml->offset), ml->size,
                                &ml->hdr, g_o2n_movie_hooks[i].name) != 0;
        }
        found += any;
        if (!any && !missing) {
            missing = g_o2n_movie_hooks[i].name;
        }
    }
    if (!found) {
        O2N_INFO("movie: the game has no movie::Decoder");
        return 0;
    }
    if (missing) {
        O2N_ERR("movie: %u of %u movie::Decoder functions found (no %s); the SDK's decoder "
                "stays, and it needs the Switch 2's video decoder",
                found, g_o2n_movie_hook_count, missing);
        return 0;
    }
    O2nMovieSdk sdk;
    memset(&sdk, 0, sizeof(sdk));
    for (uint32_t i = 0; i < g_o2n_movie_sym_count; i++) {
        const O2nMovieSym *y = &g_o2n_movie_syms[i];
        uint64_t addr = 0;
        for (uint32_t m = 0; m < g_b.lay.count && !addr; m++) {
            const O2nModuleLayout *ml = &g_b.lay.mod[m];
            const uint8_t *img = (const uint8_t *)(uintptr_t)(g_b.src + ml->offset);
            uint64_t off = y->object ? o2n_hook_find_object(img, ml->size, &ml->hdr, y->name)
                                     : o2n_hook_find(img, ml->size, &ml->hdr, y->name);
            addr = off ? g_b.dst + ml->offset + off : 0;
        }
        if (!addr && !y->optional) {
            O2N_ERR("movie: the game does not define %s, which the runtime's decoder calls; the "
                    "SDK's decoder stays, and it needs the Switch 2's video decoder",
                    y->name);
            return 0;
        }
        if (!addr) {
            O2N_INFO("movie: optional SDK function %s not found", y->name);
        }
        memcpy((uint8_t *)&sdk + y->off, &addr, sizeof(addr));
    }
    o2n_movie_set_sdk(&sdk);
    bool hooked[32] = {false};
    if (g_o2n_movie_hook_count > sizeof(hooked) / sizeof(hooked[0])) {
        snprintf(err, errsz, "movie: %u hooks, flags for %u", g_o2n_movie_hook_count,
                 (unsigned)(sizeof(hooked) / sizeof(hooked[0])));
        return -1;
    }
    int total = 0;
    for (uint32_t m = 0; m < g_b.lay.count; m++) {
        const O2nModuleLayout *ml = &g_b.lay.mod[m];
        int n = o2n_hook_install((uint8_t *)(uintptr_t)(g_b.src + ml->offset), ml->size,
                                 &ml->hdr, g_b.dst + ml->offset, t, g_o2n_movie_hooks,
                                 g_o2n_movie_hook_count, hooked, err, errsz);
        if (n < 0) {
            char tmp[160];
            snprintf(tmp, sizeof(tmp), "%s: %s", ml->name, err);
            snprintf(err, errsz, "%s", tmp);
            return -1;
        }
        if (n > 0) {
            O2N_INFO("%-8s %d movie decoder hook(s) installed", ml->name, n);
        }
        total += n;
    }
    return total;
}

/* An SDK symbol's runtime address in any module, or 0. */
static uint64_t find_sym(const char *name, bool object)
{
    for (uint32_t m = 0; m < g_b.lay.count; m++) {
        const O2nModuleLayout *ml = &g_b.lay.mod[m];
        const uint8_t *img = (const uint8_t *)(uintptr_t)(g_b.src + ml->offset);
        uint64_t off = object ? o2n_hook_find_object(img, ml->size, &ml->hdr, name)
                              : o2n_hook_find(img, ml->size, &ml->hdr, name);
        if (off) {
            return g_b.dst + ml->offset + off;
        }
    }
    return 0;
}

/* The nn::codec video decoder (vdec.c): whether the game defines every
   required entry point and every SDK function the decoder calls. With log,
   says what is missing. */
static bool vdec_complete(bool log)
{
    uint32_t found = 0, required = 0;
    const char *missing = NULL;
    for (uint32_t i = 0; i < g_o2n_vdec_hook_count; i++) {
        if (g_o2n_vdec_hook_optional[i]) {
            continue;
        }
        required++;
        if (find_sym(g_o2n_vdec_hooks[i].name, false)) {
            found++;
        } else if (!missing) {
            missing = g_o2n_vdec_hooks[i].name;
        }
    }
    if (!found) {
        if (log) {
            O2N_INFO("vdec: the game has no nn::codec video decoder");
        }
        return false;
    }
    if (missing) {
        if (log) {
            O2N_ERR("vdec: %u of %u nn::codec decoder functions found (no %s); the SDK's "
                    "decoder stays, and it needs the Switch 2's decoder service",
                    found, required, missing);
        }
        return false;
    }
    for (uint32_t i = 0; i < g_o2n_vdec_sym_count; i++) {
        if (!find_sym(g_o2n_vdec_syms[i].name, g_o2n_vdec_syms[i].object) &&
            !g_o2n_vdec_syms[i].optional) {
            if (log) {
                O2N_ERR("vdec: the game does not define %s, which the runtime's decoder calls; "
                        "the SDK's decoder stays",
                        g_o2n_vdec_syms[i].name);
            }
            return false;
        }
    }
    return true;
}

/* The nn::codec video decoder's hooks: all of them or none (vdec_complete).
   Returns the number installed, 0 when not installed, -1 with err set when
   a patch failed. */
static int install_vdec(O2nRewriteTarget *t, char *err, size_t errsz)
{
    if (!vdec_complete(true)) {
        return 0;
    }
    O2nVdecSdk sdk;
    memset(&sdk, 0, sizeof(sdk));
    for (uint32_t i = 0; i < g_o2n_vdec_sym_count; i++) {
        const O2nHookSym *y = &g_o2n_vdec_syms[i];
        uint64_t addr = find_sym(y->name, y->object);
        memcpy((uint8_t *)&sdk + y->off, &addr, sizeof(addr));
    }
    o2n_vdec_set_sdk(&sdk);
    bool hooked[128] = {false};
    if (g_o2n_vdec_hook_count > sizeof(hooked) / sizeof(hooked[0])) {
        snprintf(err, errsz, "vdec: %u hooks, flags for %u", g_o2n_vdec_hook_count,
                 (unsigned)(sizeof(hooked) / sizeof(hooked[0])));
        return -1;
    }
    int total = 0;
    for (uint32_t m = 0; m < g_b.lay.count; m++) {
        const O2nModuleLayout *ml = &g_b.lay.mod[m];
        int n = o2n_hook_install((uint8_t *)(uintptr_t)(g_b.src + ml->offset), ml->size,
                                 &ml->hdr, g_b.dst + ml->offset, t, g_o2n_vdec_hooks,
                                 g_o2n_vdec_hook_count, hooked, err, errsz);
        if (n < 0) {
            char tmp[160];
            snprintf(tmp, sizeof(tmp), "%s: %s", ml->name, err);
            snprintf(err, errsz, "%s", tmp);
            return -1;
        }
        if (n > 0) {
            O2N_INFO("%-8s %d nn::codec decoder hook(s) installed", ml->name, n);
        }
        total += n;
    }
    return total;
}

#define FAIL(...)                                                                                  \
    do {                                                                                           \
        snprintf(err, errsz, __VA_ARGS__);                                                         \
        O2N_ERR("boot failed: %s", err);                                                           \
        goto fail;                                                                                 \
    } while (0)

static void log_memory(const char *when)
{
    u64 total = 0, used = 0;
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    O2N_INFO("memory %s: total %lu MiB, used %lu MiB, free %lu MiB", when,
             (unsigned long)(total >> 20), (unsigned long)(used >> 20),
             (unsigned long)((total - used) >> 20));
}

/* Resource limits of the application group. pm gives applications 96
   threads, 0 events, 32 transfer memories and 1 session; the launcher and
   the game share them. */
static void log_limits(const char *when)
{
    u64 h = 0;
    if (R_FAILED(svcGetInfo(&h, InfoType_ResourceLimit, INVALID_HANDLE, 0)) || !h) {
        O2N_INFO("limits %s: unavailable", when);
        return;
    }
    static const char *const names[] = {"memory", "threads", "events", "tmem", "sessions"};
    char line[160];
    size_t len = 0;
    for (int r = LimitableResource_Threads; r <= LimitableResource_Sessions; r++) {
        s64 cur = -1, max = -1;
        svcGetResourceLimitCurrentValue(&cur, (Handle)h, (LimitableResource)r);
        svcGetResourceLimitLimitValue(&max, (Handle)h, (LimitableResource)r);
        len += (size_t)snprintf(line + len, sizeof(line) - len, " %s %ld/%ld", names[r],
                                (long)cur, (long)max);
    }
    svcCloseHandle((Handle)h);
    O2N_INFO("limits %s (used/max):%s", when, line);
}

/* libnx: 0 = for an NSO, keep the applet open until process exit and leave
   through ISelfController Exit; 2 = close it when appletExit is called. */
extern u32 __nx_applet_exit_mode;

/* Sends ISelfController Exit; am then ends the process. Returns only if it
   could not be sent, or if the process is still alive 5 s later. */
static Result send_exit(Service *self, const char *via)
{
    O2N_INFO("sending ISelfController Exit (%s)", via);
    o2n_logfile_pump();
    Result rc = serviceDispatch(self, 0);
    O2N_INFO("ISelfController Exit -> 0x%x; waiting for am to end the process", rc);
    o2n_logfile_pump();
    if (R_SUCCEEDED(rc)) {
        for (int i = 0; i < 50; i++) {
            svcSleepThread(100000000ULL);
        }
        O2N_ERR("am did not end the process within 5 s of Exit");
    }
    return rc;
}

/* am's ISelfController through a new appletOE session, opened by hand.
   libnx's appletInitialize is not used: it waits for a focus message, which
   never came when the game had already received it (run 8: the process hung
   there with a black screen). */
static Result exit_through_new_session(void)
{
    Service ao, proxy, self;
    Result rc = 0;
    int tries;
    /* am frees appletOE's single session once it has seen the game's close. */
    for (tries = 1; tries <= 40; tries++) {
        rc = smGetService(&ao, "appletOE");
        if (R_SUCCEEDED(rc)) {
            break;
        }
        svcSleepThread(25000000ULL);
    }
    if (R_FAILED(rc)) {
        O2N_ERR("appletOE: no session (0x%x after %d tries)", rc, tries);
        return rc;
    }
    /* OpenApplicationProxy: reserved u64 0, pid, process handle. am answers
       0x19280 while it is not ready; official code retries. */
    u64 reserved = 0;
    for (tries = 1; tries <= 40; tries++) {
        rc = serviceDispatchIn(&ao, 0, reserved, .in_send_pid = true, .in_num_handles = 1,
                               .in_handles = {CUR_PROCESS_HANDLE}, .out_num_objects = 1,
                               .out_objects = &proxy);
        if ((rc & 0x3FFFFF) != 0x19280) {
            break;
        }
        svcSleepThread(25000000ULL);
    }
    if (R_FAILED(rc)) {
        O2N_ERR("appletOE OpenApplicationProxy: 0x%x (%d tries)", rc, tries);
        return rc;
    }
    rc = serviceDispatch(&proxy, 1, .out_num_objects = 1, .out_objects = &self);
    if (R_FAILED(rc)) {
        O2N_ERR("IApplicationProxy GetSelfController: 0x%x", rc);
        return rc;
    }
    return send_exit(&self, "new appletOE session");
}

/* Leave the way an application normally does: through am's ISelfController
   Exit. A bare svcExitProcess makes the system show "The software was closed
   because an error occurred" (seen on hardware, also after pm:shell
   TerminateProcess).
   First choice: the game's own ISelfController, which the IPC trace follows;
   no new session is needed (the application may create only one, its sm:
   connection, which the game holds). If that session is gone (am closes a
   session on an unknown command), close the game's sessions, reconnect to
   sm and open appletOE by hand. */
static void NX_NORETURN leave(void)
{
    uint32_t h = 0, id = 0;
    if (o2n_ipc_find_object(O2N_IF_AM_SELF, &h, &id)) {
        Service self = {.session = h, .own_handle = 0, .object_id = id, .pointer_buffer_size = 0};
        char via[64];
        o2n_snprintf(via, sizeof(via), "the game's session 0x%x, object %u", h, id);
        send_exit(&self, via);
    } else {
        O2N_INFO("the game holds no ISelfController");
    }
    uint32_t hs[512];
    uint32_t n = o2n_ipc_take_all(hs, 512);
    for (uint32_t k = 0; k < n; k++) {
        svcCloseHandle(hs[k]);
    }
    O2N_INFO("closed %u game sessions; reconnecting to sm to exit through a new am session", n);
    o2n_logfile_pump();
    Result rc = o2n_sm_reopen();
    if (R_SUCCEEDED(rc)) {
        rc = exit_through_new_session();
    }
    O2N_ERR("exit through am failed (0x%x); exiting directly", rc);
    o2n_logfile_close();
    svcExitProcess();
    __builtin_unreachable();
}

/* Boot watchdog, from the end of the self-tests to the game thread's start.
   Log lines reach the card only when the launcher's main thread writes them
   (o2n_logfile_pump), so a stop of that thread in these steps left a log
   that ended at the clock line and nothing else (one title, with
   diagnostics on: no crash report either). If the main thread has not
   started the game 5 s after the self-tests, this thread logs the step it
   is in, its registers and call chain (paused only to copy them) and writes
   the log. It changes nothing else. */
static const char *volatile g_boot_step = "the self-tests";
static volatile bool g_boot_started;
static Thread g_boot_wd;
static bool g_boot_wd_on;

static void boot_step(const char *what)
{
    g_boot_step = what;
    o2n_logfile_pump();
}

static void boot_wd_main(void *arg)
{
    (void)arg;
    for (int i = 0; i < 50 && !g_boot_started; i++) {
        svcSleepThread(100000000LL);
    }
    if (g_boot_started) {
        return;
    }
    Handle h = envGetMainThreadHandle();
    ThreadContext ctx;
    Result rc = svcSetThreadActivity(h, ThreadActivity_Paused);
    if (R_SUCCEEDED(rc)) {
        rc = svcGetThreadContext3(&ctx, h);
        if (R_SUCCEEDED(rc)) {
            char pc[48], lr[48];
            o2n_gate_describe(ctx.pc.x, pc, sizeof(pc));
            o2n_gate_describe(ctx.lr, lr, sizeof(lr));
            O2N_ERR("boot: the launcher's main thread is still at \"%s\" 5 s after the "
                    "self-tests: pc %s, lr %s, call chain:",
                    g_boot_step, pc, lr);
            o2n_gate_log_backtrace(O2N_LOG_ERROR, ctx.fp);
        }
        svcSetThreadActivity(h, ThreadActivity_Runnable);
    }
    if (R_FAILED(rc)) {
        O2N_ERR("boot: the launcher's main thread is still at \"%s\" 5 s after the "
                "self-tests (its registers could not be read: 0x%x)",
                g_boot_step, rc);
    }
    o2n_logfile_pump();
}

static void boot_wd_start(void)
{
    g_boot_wd_on = R_SUCCEEDED(threadCreate(&g_boot_wd, boot_wd_main, NULL, NULL, 0x4000, 0x2C,
                                            -2)) &&
                   R_SUCCEEDED(threadStart(&g_boot_wd));
}

static void boot_wd_stop(void)
{
    g_boot_started = true;
    if (g_boot_wd_on) {
        threadWaitForExit(&g_boot_wd);
        threadClose(&g_boot_wd);
        g_boot_wd_on = false;
    }
}

/* After the launcher's applet is closed: check, and log, that appletOE has a
   free session again before the game asks for one. */
static void probe_applet_free(void)
{
    Result rc = 0;
    int tries;
    for (tries = 1; tries <= 40; tries++) {
        Service s;
        rc = smGetService(&s, "appletOE");
        if (R_SUCCEEDED(rc)) {
            serviceClose(&s);
            break;
        }
        svcSleepThread(25000000ULL);
    }
    O2N_INFO("appletOE after closing the launcher's applet: 0x%x (try %d)", rc,
             tries > 40 ? 40 : tries);
    o2n_logfile_pump(); /* (12-24) exp446: the whole console stood still somewhere between the pump before the applet's end and the next one */
    svcSleepThread(50000000ULL); /* let am see the probe's close too */
}

static void log_block(const char *what, uint64_t addr)
{
    MemoryInfo mi;
    u32 pi;
    Result rc = svcQueryMemory(&mi, &pi, addr);
    O2N_INFO("  %-14s 0x%lx: block 0x%lx+0x%lx type 0x%x perm %x attr %x (0x%x)", what,
             (unsigned long)addr, (unsigned long)mi.addr, (unsigned long)mi.size, mi.type,
             mi.perm, mi.attr, rc);
}

/* Where the heap really is, from every source, right before the game runs. */
static void log_heap_layout(uint64_t reserve)
{
    u64 start = 0, size = 0;
    svcGetInfo(&start, InfoType_HeapRegionAddress, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&size, InfoType_HeapRegionSize, CUR_PROCESS_HANDLE, 0);
    uint64_t base = o2n_heap_base();
    O2N_INFO("heap: launcher base 0x%lx, kernel region 0x%lx+0x%lx, reserve 0x%lx",
             (unsigned long)base, (unsigned long)start, (unsigned long)size,
             (unsigned long)reserve);
    log_block("region start", start);
    log_block("launcher base", base);
    log_block("arena source", g_b.src);
    log_block("stack source", g_b.stack_src);
    log_block("reserve end-1", base + reserve - 1);
    log_block("reserve end", base + reserve);
}

static void log_header(const O2nConfig *cfg, const char *game, const char *name)
{
    u32 hos = hosversionGet();
    char build[2 * BUILD_ID_SHOWN + 1];
    own_build_id(build, sizeof(build));
    O2N_HEAD("%s: Ounce2NX %s runtime (build %s), firmware %u.%u.%u%s, folder \"%s\"", name[0] ? name : game, O2N_VERSION, build, HOSVER_MAJOR(hos), HOSVER_MINOR(hos),
             HOSVER_MICRO(hos), hosversionIsAtmosphere() ? " (Atmosphere)" : "", game);
    if (g_o2n_once_files) {
        O2N_INFO("settings: one-shot test files taken:%s%s%s (the game's own are untouched; the next start reads them)",
                 g_o2n_once_files & 1u ? " game.once.ini" : "", g_o2n_once_files & 2u ? " settings.once.ini" : "",
                 g_o2n_once_files & 4u ? " game.once.ini REFUSED" : "");
    }
    O2N_INFO_LONG("settings: log_level %s, svc_trace %s, ipc_trace %s, boot_stop %s, retry_stop %u, "
             "overlay %s, video_capture %s, render %ux%u, upscaling %s, dynamic %s, "
             "dynamic_floor %ux%u, texture_size %u, docked_output %u, fps_limit %u, "
             "diagnostics %s, draw_timing %s, draw_dump_sticks %s, save_commit %s",
             o2n_level_name(cfg->log_level), o2n_trace_name(cfg->svc_trace),
             o2n_trace_name(cfg->ipc_trace), o2n_stop_name(cfg->boot_stop), cfg->retry_stop,
             cfg->overlay ? "on" : "off", cfg->video_capture ? "on" : "off", cfg->render_w,
             cfg->render_h, cfg->upscaling[0] ? cfg->upscaling : "none",
             cfg->dynamic ? "on" : "off", cfg->floor_w, cfg->floor_h, cfg->texture_size,
             cfg->docked_output,
             cfg->fps_limit, cfg->diagnostics ? "on" : "off", cfg->draw_timing ? "on" : "off",
             cfg->draw_dump_sticks ? "on" : "off", cfg->save_commit_off ? "off" : "on");
    O2N_INFO("launcher image o2n at 0x%lx..0x%lx, heap base 0x%lx",
             (unsigned long)g_o2n_self_start, (unsigned long)g_o2n_self_end,
             (unsigned long)o2n_heap_base());
    log_memory("at start");
    log_limits("at start");
}

static void o2n_save_user_tick(void); /* P3R fork, below */

/* (sf204) for reads from the PC: the supervisor's rounds, what they took in us, the longest, those over 1 ms. */
volatile uint32_t g_o2n_sup_us[4];

/* (7.32) What the last fixes saw, a line in the log after three minutes and then every ten: the log of a player holds errors only otherwise. */
extern volatile uint32_t g_o2n_uie_masks[3], g_o2n_idle_n[6]; /* nvn_dk.c, idle.h */
extern volatile uint32_t g_o2n_free_least; /* gate.c */
static void tally_tick(void)
{
    static u64 next;
    static uint32_t least = ~0u;
    const uint32_t frames = __atomic_load_n(&g_o2n_gfx.frames, __ATOMIC_RELAXED), room = g_o2n_texpool_now[2];
    if (!frames) {
        return;
    }
    if (frames > 300u && room && room < least) {
        least = room;
    }
    const u64 now = armTicksToNs(armGetSystemTick()) / 1000000000ull;
    if (!next) {
        next = now + 180u;
    }
    if (now < next) {
        return;
    }
    next = now + 600u;
    O2N_HEAD("so far: %u frames, frame generation %s; masks of the interface: %u torn, %u stayed for what shows, %u the other way round; poses: %u looked at, %u seen before (order %u to %u), %u not read, %u other", frames,
             g_o2n_fg_on ? "on" : "off", g_o2n_uie_masks[0], g_o2n_uie_masks[1], g_o2n_uie_masks[2], g_o2n_idle_n[0], g_o2n_idle_n[1], g_o2n_idle_n[2], g_o2n_idle_n[3], g_o2n_idle_n[4], g_o2n_idle_n[5]);
    O2N_HEAD("memory so far: textures %u MB of %u, room %u MB, the least %u, the least left %u; targets %ux%u: %u changes, emptied %u, left alone %u + %u, let go of first %u (%u us)", g_o2n_texpool_now[1],
             g_o2n_texpool_now[0], room, least == ~0u ? 0u : least, g_o2n_free_least == ~0u ? 0u : g_o2n_free_least, g_o2n_rt_size_n[3] & 0xFFFFu, g_o2n_rt_size_n[3] >> 16, g_o2n_rt_size_n[2], g_o2n_rt_n[1],
             g_o2n_rt_n[0], g_o2n_rt_hold_n[1], g_o2n_rt_hold_n[2], g_o2n_rt_hold_n[3]);
}

static void supervise(Handle game_thread)
{
    svcSetThreadPriority(CUR_THREAD_HANDLE, SUPERVISOR_PRIORITY);
    /* Applications cannot create kernel events (pm's EventCountMax is 0), so
       the stop reason is polled; the stopping thread parks, so 100 ms of
       latency costs nothing. */
    bool main_alive = true;
    u64 last = armGetSystemTick();
    for (;;) {
        if (__atomic_load_n(&g_o2n_stop.reason, __ATOMIC_ACQUIRE) != O2N_STOP_NONE) {
            break;
        }
        if (main_alive) {
            s32 idx = -1;
            Result rc = svcWaitSynchronization(&idx, &game_thread, 1, o2n_stall_wait_ns());
            if (R_SUCCEEDED(rc)) {
                O2N_INFO("game main thread exited; other game threads keep running");
                main_alive = false;
            }
        } else {
            svcSleepThread(o2n_stall_wait_ns());
        }
        const u64 round = armGetSystemTick(); /* (sf204) */
        o2n_reclaim_tick();
        o2n_refresh_tick(); /* P3R fork (sf77): display_rate_test */
        o2n_texpool_tick(); /* (sf180): texture_pool */
        o2n_gate_kept_tick(); /* (sf241) */
        if (g_gc_time && __atomic_load_n(&g_o2n_gfx.frames, __ATOMIC_RELAXED) >= 30u) { /* (sf245) the game's data are there, and its settings read */
            o2n_gc_ready(g_gc_fn[0], g_gc_fn[1], g_gc_base, g_gc_time);
            g_gc_time = 0;
        }
        o2n_stall_gap_tick();
        o2n_save_user_tick();
        o2n_saves_tick(); /* (sf581) */
        o2n_mods_tick(__atomic_load_n(&g_o2n_gfx.frames, __ATOMIC_RELAXED)); /* (7.32) */
        o2n_objects_tick(); /* (7.32) */
        o2n_films_rest(); /* (7.32) */
        tally_tick();
        o2n_diagfile_tick(); /* one write of a diagnostic file, if one is queued */
        /* (sf204) the lines below only when the log takes them: at this priority they hold up whatever runs on this core */
        if (o2n_log_get_level() < O2N_LOG_INFO && armTicksToNs(armGetSystemTick() - last) >= STATUS_EVERY_NS) {
            last = armGetSystemTick();
            o2n_stall_tick();
            if (g_vib_flag && !*(volatile uint8_t *)(uintptr_t)g_vib_flag) {
                *(volatile uint8_t *)(uintptr_t)g_vib_flag = 1;
            }
        }
        if (armTicksToNs(armGetSystemTick() - last) >= STATUS_EVERY_NS) {
            last = armGetSystemTick();
            uint32_t keys;
            uint64_t calls, fails;
            o2n_ipc_stats(&keys, &calls, &fails);
            O2N_INFO("status: %lu svc calls, %lu ipc calls (%lu failed, %u distinct), %lu "
                     "threads created",
                     (unsigned long)g_o2n_gate_stats.svc_calls, (unsigned long)calls,
                     (unsigned long)fails, keys,
                     (unsigned long)g_o2n_gate_stats.threads_created);
            o2n_ipc_log_busiest();
            o2n_texpool_report();
            o2n_pagecache_report(false);
            {
                static char last_census[512];
                char census[512];
                uint32_t open;
                o2n_ipc_session_census(census, sizeof(census), &open);
                if (strcmp(census, last_census) != 0) {
                    o2n_strlcpy(last_census, census, sizeof(last_census));
                    O2N_INFO("status: game sessions: %u open: %s", open, census);
                }
            }
            {
                static uint64_t last_fs;
                uint64_t fs_sent, fs_waited;
                uint32_t fs_longest;
                o2n_ipc_fs_stats(&fs_sent, &fs_waited, &fs_longest);
                if (fs_sent != last_fs) {
                    last_fs = fs_sent;
                    O2N_INFO("status: game fsp-srv: %lu requests on its one session, %lu sent "
                             "while another was in flight (longest of those %u us since the "
                             "last line)",
                             (unsigned long)fs_sent, (unsigned long)fs_waited, fs_longest);
                }
            }
            {
                static uint64_t last_reads, last_bytes, last_ticks;
                uint64_t reads, bytes, ticks = o2n_romfs_io_ticks();
                o2n_romfs_io_stats(&reads, &bytes);
                uint64_t longest = o2n_romfs_io_take_max();
                if (reads != last_reads) {
                    uint32_t fread, ftotal;
                    o2n_romfs_io_files(&fread, &ftotal);
                    O2N_INFO("romfs: %lu reads, %lu KiB since the last status line (%lu KiB "
                             "each on average) in %lu ms, the longest %lu ms; %u of %u files "
                             "read so far",
                             (unsigned long)(reads - last_reads),
                             (unsigned long)((bytes - last_bytes) >> 10),
                             (unsigned long)(((bytes - last_bytes) >> 10) / (reads - last_reads)),
                             (unsigned long)(armTicksToNs(ticks - last_ticks) / 1000000ull),
                             (unsigned long)(armTicksToNs(longest) / 1000000ull), fread, ftotal);
                }
                last_reads = reads;
                last_bytes = bytes;
                last_ticks = ticks;
            }
            o2n_commit_log_status(false);
            o2n_gate_phys_status(false);
            o2n_reclaim_log_status(false);
            o2n_nvn_mem_status(false);
            o2n_nvn_pkg_status(false);
            o2n_stall_tick();
            /* In case the game's start-up cleared module BSS after boot set
               the flag. */
            if (g_vib_flag && !*(volatile uint8_t *)(uintptr_t)g_vib_flag) {
                *(volatile uint8_t *)(uintptr_t)g_vib_flag = 1;
                static bool told;
                if (!told) {
                    told = true;
                    O2N_INFO("vibration: the Nx compatible flag was cleared after boot; set "
                             "again");
                }
            }
        }
        o2n_logfile_pump();
        const uint32_t took = (uint32_t)(armTicksToNs(armGetSystemTick() - round) / 1000u);
        g_o2n_sup_us[0]++;
        g_o2n_sup_us[1] += took;
        g_o2n_sup_us[2] = took > g_o2n_sup_us[2] ? took : g_o2n_sup_us[2];
        g_o2n_sup_us[3] += took > 1000u;
    }

    o2n_refresh_restore("the game stopped"); /* P3R fork (sf77): the panel back at 60 Hz first */
    /* Let the stopping thread finish its log lines. */
    svcSleepThread(50000000ULL);
    o2n_diagfile_finish(3000000000ULL);
    const O2nStopInfo *s = &g_o2n_stop;
    int reason = __atomic_load_n(&s->reason, __ATOMIC_ACQUIRE);
    char site[48];
    o2n_gate_describe(s->site, site, sizeof(site));
    const char *rname = reason >= 0 && reason < (int)O2N_ARRAY_SIZE(k_stop_names)
                            ? k_stop_names[reason]
                            : "?";
    O2N_INFO("game stopped: %s%s%s (code 0x%lx, 0x%lx, 0x%lx) at %s on thread %lu", rname,
             s->what[0] ? ": " : "", s->what, (unsigned long)s->code, (unsigned long)s->arg0,
             (unsigned long)s->arg1, site, (unsigned long)s->thread_id);
    if (reason != O2N_STOP_EXIT) {
        o2n_mods_fell(); /* (7.32) */
    }

    O2N_INFO("svc counts:");
    char line[200];
    size_t len = 0;
    for (unsigned n = 0; n < 0x100; n++) {
        uint64_t c = g_o2n_gate_stats.svc_by_num[n];
        if (!c) {
            continue;
        }
        len += (size_t)o2n_snprintf(line + len, sizeof(line) - len, " %02x:%lu", n,
                                    (unsigned long)c);
        if (len > 150) {
            O2N_INFO("%s", line);
            len = 0;
        }
    }
    if (len) {
        O2N_INFO("%s", line);
    }
    uint32_t keys;
    uint64_t calls, fails;
    o2n_ipc_stats(&keys, &calls, &fails);
    O2N_INFO("ipc: %lu calls, %lu failed, %u distinct commands", (unsigned long)calls,
             (unsigned long)fails, keys);
    {
        uint64_t fs_sent, fs_waited;
        uint32_t fs_longest;
        o2n_ipc_fs_stats(&fs_sent, &fs_waited, &fs_longest);
        O2N_INFO("ipc: game fsp-srv: %lu requests on its one session, %lu sent while another "
                 "was in flight",
                 (unsigned long)fs_sent, (unsigned long)fs_waited);
    }
    o2n_commit_log_status(true);
    o2n_gate_phys_status(true);
    o2n_stall_final();
    o2n_pagecache_report(true); /* (sf181) */
    o2n_reclaim_log_status(true);
    o2n_nvn_mem_status(true);
    o2n_nvn_pkg_status(true);
    o2n_logfile_pump();

    char summary[300], mem[64] = "";
    if (g_o2n_gate.lazy) {
        snprintf(mem, sizeof(mem), " Lazy memory: %lu MiB mapped.",
                 (unsigned long)(o2n_commit_bytes(&g_o2n_commit) >> 20));
    }
    snprintf(summary, sizeof(summary),
             "Game ran and stopped: %s%s%s at %s (code 0x%lx, 0x%lx). %lu SVCs, %lu IPC calls.%s",
             rname, s->what[0] ? " " : "", s->what, site, (unsigned long)s->code,
             (unsigned long)s->arg0,
             (unsigned long)g_o2n_gate_stats.svc_calls, (unsigned long)calls, mem);
    o2n_summary_write(summary);
    O2N_INFO("report written");
    leave();
}

/* Handheld clocks, by game.ini's handheld_clocks (the desktop app's choice
   per game, retail by default).
   retail: apm's performance configuration 0x92220008, CPU 1020, GPU 460.8
   and memory 1331.2 MHz (switchbrew PTM services); the console's default
   for handheld mode runs the GPU at 307.2 MHz. The Switch 1 SDK's
   nn::oe::SetPerformanceConfiguration takes only 0x10001, 0x20003, 0x20004
   and 0x92220008, so 0x92220008 is the fastest a retail game can ask for in
   handheld mode. Confirmed on hardware: apm took it over the default
   0x20003, and gameplay ran at GPU 461 MHz.
   memory_1600: 0x92220007, the same with memory at 1600 MHz. It is in the
   system's list (switchbrew) but not one a game can pick through the SDK.
   UNVERIFIED on hardware: whether apm takes it, and whether memory then
   runs at 1600 MHz (the "clocks at boot" line, read from clkrst right after
   this, shows it in handheld mode). When apm refuses it, or reads back
   something else, the runtime asks for 0x92220008 instead.
   system: no request; handheld mode keeps the system's configuration.
   Only handheld mode (PerformanceMode 0) is set; docked mode keeps the
   system's choice. A clock tool such as sys-clk still overrides it. The
   apm sessions stay open for the whole run, so the configuration holds
   whether or not it outlasts them (unknown). */
#define HANDHELD_RETAIL_MAX 0x92220008u
#define HANDHELD_MEMORY_1600 0x92220007u

static const char *clocks_label(u32 conf)
{
    return conf == HANDHELD_RETAIL_MAX
               ? "the retail maximum: CPU 1020, GPU 460.8, memory 1331.2 MHz"
               : "memory_1600: CPU 1020, GPU 460.8, memory 1600 MHz by the system's list "
                 "(unverified)";
}

/* P3R fork: the game's save data and the SD card, at boot while sm is open. Each user's
   account save of this title that exists is copied to <game>/save-backup/<uid>/ (a backup,
   and the way to read what the game writes). Root files only (P3R keeps /SaveData001..015
   there). (sf581) What comes from the card into them is the menu's to ask for: saves.c.
   The copy of the start before goes only once the new one lies beside it whole: a card that is full or a console
   that goes off half way would otherwise leave neither. An empty file is nothing to keep, and takes no copy's place. */
static bool save_copy(const char *from, const char *to)
{
    char part[528];
    snprintf(part, sizeof(part), "%s.new", to);
    FILE *f = fopen(from, "rb");
    if (!f) {
        return false;
    }
    bool ok = false;
    if (fseek(f, 0, SEEK_END) == 0) {
        long n = ftell(f);
        ok = n == 0;
        if (n > 0 && fseek(f, 0, SEEK_SET) == 0) {
            uint8_t *b = malloc((size_t)n);
            if (b && fread(b, 1, (size_t)n, f) == (size_t)n) {
                FILE *o = fopen(part, "wb");
                if (o) {
                    ok = fwrite(b, 1, (size_t)n, o) == (size_t)n;
                    ok = fclose(o) == 0 && ok;
                    if (ok) {
                        remove(to); /* a rename does not take the place of a file here */
                        ok = rename(part, to) == 0;
                    } else {
                        remove(part);
                    }
                }
            }
            free(b);
        }
    }
    fclose(f);
    return ok;
}

/* Writes <game>/save-user.txt once the game has opened its account save (ipc.c keeps that
   save's user in g_o2n_save_uid). Supervisor thread. */
static void o2n_save_user_tick(void)
{
    static bool done;
    if (done || !__atomic_load_n(&g_o2n_save_uid_set, __ATOMIC_ACQUIRE)) {
        return;
    }
    done = true;
    const char *dir = o2n_nvn_write_dir();
    if (!dir || !dir[0]) {
        return;
    }
    char path[512], want[40], have[40] = {0};
    snprintf(path, sizeof(path), "%s/save-user.txt", dir);
    snprintf(want, sizeof(want), "%016lx%016lx", (unsigned long)g_o2n_save_uid[1],
             (unsigned long)g_o2n_save_uid[0]);
    FILE *f = fopen(path, "r");
    if (f) {
        if (!fgets(have, sizeof(have), f)) {
            have[0] = 0;
        }
        fclose(f);
    }
    if (strncmp(have, want, 32) == 0) {
        return;
    }
    f = fopen(path, "w");
    if (f) {
        fprintf(f, "%s\n", want);
        fclose(f);
        O2N_INFO("saves: the game's save user %s noted in save-user.txt (backups and imports from "
                 "the next boot)",
                 want);
    }
}

/* Deletes a folder of files (no subfolders), so a rename can take its name. */
static void save_drop_dir(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d) {
        return;
    }
    char path[512];
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_type == DT_DIR) {
            continue;
        }
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        remove(path);
    }
    closedir(d);
    rmdir(dir);
}

/* P3R fork (sf170): the settings' save_dir: <game>/<name>/ filled from the save mounted as o2nsave if the folder is not there
   yet, and the game's account save sent to it. */
static void save_test_dir(const char *dir, const char *name)
{
    char path[512], to[512], from[512];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    DIR *d = opendir(path);
    if (d) {
        closedir(d);
    } else {
        unsigned saved = 0, failed = 0;
        mkdir(path, 0777);
        d = opendir("o2nsave:/");
        struct dirent *e;
        while (d && (e = readdir(d)) != NULL) {
            if (e->d_type == DT_DIR) {
                continue;
            }
            snprintf(from, sizeof(from), "o2nsave:/%s", e->d_name);
            snprintf(to, sizeof(to), "%s/%s", path, e->d_name);
            save_copy(from, to) ? saved++ : failed++;
        }
        if (d) {
            closedir(d);
        }
        O2N_INFO("saves: %s made from the player's save: %u file(s), %u failed", path, saved, failed);
    }
    const char *root = strchr(path, ':');
    root = root ? root + 1 : path;
    o2n_ipc_set_save_dir(root);
    O2N_INFO("saves: save_dir: the game reads and writes %s; the account save is not opened by it", root);
}

static void save_transfer(const O2nConfig *cfg)
{
    const char *dir = o2n_nvn_write_dir();
    if (!dir || !dir[0]) {
        return;
    }
    /* The user comes from <game>/save-user.txt, which the runtime writes when the game opens
       its account save (o2n_save_user_tick): acc:u0 is not opened here, since an application's
       InitializeApplicationInfo before the game's own made the game crash at boot (exp49,
       exp50: a data abort at sdk+0x196828 from main+0xda7b64, 8 s in). */
    char rem[256], path[512], to[512];
    AccountUid uids[1];
    s32 n = 0;
    Result rc;
    snprintf(path, sizeof(path), "%s/save-user.txt", dir);
    FILE *uf = fopen(path, "r");
    if (uf) {
        char hex[40] = {0};
        if (fgets(hex, sizeof(hex), uf) && strlen(hex) >= 32) {
            char hi[17], lo[17];
            memcpy(hi, hex, 16);
            hi[16] = 0;
            memcpy(lo, hex + 16, 16);
            lo[16] = 0;
            uids[0].uid[1] = strtoull(hi, NULL, 16);
            uids[0].uid[0] = strtoull(lo, NULL, 16);
            n = (uids[0].uid[0] || uids[0].uid[1]) ? 1 : 0;
        }
        fclose(uf);
    }
    if (!n) {
        O2N_INFO("saves: no save-user.txt yet (written once the game opens its save); no save "
                 "backup or import this boot");
        return;
    }
    snprintf(rem, sizeof(rem), "%s/save-remove", dir);
    /* <game>/save-remove/: each file's name is deleted from the saves (after the backup). */
    DIR *idir = opendir(rem);
    bool removal = idir != NULL;
    if (idir) {
        closedir(idir);
    }
    for (s32 i = 0; i < n; i++) {
        rc = fsdevMountSaveData("o2nsave", 0, uids[i]);
        if (R_FAILED(rc)) {
            continue; /* this user has no save of the title yet */
        }
        char uid[40];
        snprintf(uid, sizeof(uid), "%016lx%016lx", (unsigned long)uids[i].uid[1],
                 (unsigned long)uids[i].uid[0]);
        snprintf(path, sizeof(path), "%s/save-backup", dir);
        mkdir(path, 0777);
        snprintf(path, sizeof(path), "%s/save-backup/%s", dir, uid);
        mkdir(path, 0777);
        unsigned saved = 0, failed = 0;
        DIR *d = opendir("o2nsave:/");
        if (d) {
            struct dirent *e;
            while ((e = readdir(d)) != NULL) {
                if (e->d_type == DT_DIR) {
                    continue;
                }
                snprintf(path, sizeof(path), "o2nsave:/%s", e->d_name);
                snprintf(to, sizeof(to), "%s/save-backup/%s/%s", dir, uid, e->d_name);
                save_copy(path, to) ? saved++ : failed++;
            }
            closedir(d);
        }
        unsigned removed = 0;
        if (removal && failed) { /* nothing goes that has no copy: at the next start, perhaps */
            O2N_ERR("saves: user %s: %u file(s) could not be backed up: nothing named in save-remove is deleted", uid, failed);
            removal = false;
        }
        if (removal) {
            DIR *rd = opendir(rem);
            if (rd) {
                struct dirent *e;
                while ((e = readdir(rd)) != NULL) {
                    if (e->d_type == DT_DIR) {
                        continue;
                    }
                    snprintf(path, sizeof(path), "o2nsave:/%s", e->d_name);
                    removed += remove(path) == 0;
                }
                closedir(rd);
            }
            rc = fsdevCommitDevice("o2nsave");
            if (R_FAILED(rc)) {
                O2N_ERR("saves: user %s: commit of the removals 0x%x", uid, rc);
            }
            O2N_INFO("saves: user %s: %u file(s) named in save-remove deleted", uid, removed);
        }
        if (cfg->save_dir[0]) {
            save_test_dir(dir, cfg->save_dir);
        }
        fsdevUnmountDevice("o2nsave");
        O2N_INFO("saves: user %s: %u file(s) backed up to save-backup/%s (%u failed)", uid, saved, uid, failed);
    }
    if (removal) {
        snprintf(to, sizeof(to), "%s/save-remove.done", dir);
        save_drop_dir(to);
        if (rename(rem, to) != 0) {
            /* A folder inside the old one keeps it where it is. The names must not stay all the same, or every start from now on would
               empty those slots again, whatever has been saved in them since. */
            save_drop_dir(rem);
            O2N_ERR("saves: save-remove could not be renamed to save-remove.done: its files are deleted instead");
        }
    }
}

static void handheld_clocks(const O2nGameInfo *gi)
{
    if (gi->clocks_bad_line) {
        O2N_ERR("%s line %u: handheld_clocks must be retail, memory_1600 or system; retail is "
                "used",
                O2N_GAME_INFO_NAME, gi->clocks_bad_line);
    }
    Result rc = apmInitialize();
    if (R_FAILED(rc)) {
        O2N_ERR("clocks: apm failed (0x%x); handheld mode keeps the system's clocks", rc);
        return;
    }
    u32 was = 0, now = 0;
    Result grc = apmGetPerformanceConfiguration(ApmPerformanceMode_Normal, &was);
    if (gi->handheld_clocks == O2N_CLOCKS_SYSTEM) {
        O2N_INFO("clocks: handheld_clocks = system: no request; handheld configuration 0x%x%s",
                 was, R_SUCCEEDED(grc) ? "" : " (unread)");
        return;
    }
    u32 want = gi->handheld_clocks == O2N_CLOCKS_MEMORY_1600 ? HANDHELD_MEMORY_1600
                                                             : HANDHELD_RETAIL_MAX;
    rc = apmSetPerformanceConfiguration(ApmPerformanceMode_Normal, want);
    if (want == HANDHELD_MEMORY_1600) {
        bool read = R_SUCCEEDED(rc) &&
                    R_SUCCEEDED(apmGetPerformanceConfiguration(ApmPerformanceMode_Normal, &now));
        if (R_FAILED(rc) || !read || now != want) {
            if (R_FAILED(rc)) {
                O2N_ERR("clocks: apm refused handheld configuration 0x%x (0x%x); asking for the "
                        "retail maximum instead",
                        want, rc);
            } else {
                O2N_ERR("clocks: apm took handheld configuration 0x%x but reads 0x%x%s; asking "
                        "for the retail maximum instead",
                        want, now, read ? "" : " (unread)");
            }
            want = HANDHELD_RETAIL_MAX;
            rc   = apmSetPerformanceConfiguration(ApmPerformanceMode_Normal, want);
        }
    }
    if (R_FAILED(rc)) {
        O2N_ERR("clocks: apm refused handheld configuration 0x%x (0x%x); handheld mode keeps "
                "the system's (0x%x)",
                want, rc, was);
        return;
    }
    if (R_FAILED(apmGetPerformanceConfiguration(ApmPerformanceMode_Normal, &now))) {
        now = 0;
    }
    O2N_INFO("clocks: handheld configuration 0x%x%s -> 0x%x (%s); docked mode keeps the "
             "system's; a clock tool still overrides it",
             was, R_SUCCEEDED(grc) ? "" : " (unread)", now, clocks_label(want));
}

/* Album pictures made 1280x720 (ipc.c): scratch memory from the GPU arena,
   on the game thread that saves. After the reply the arena's free end goes
   back to the system. */
static void ipc_scratch_free(void *p)
{
    o2n_gpu_arena_free(p);
    o2n_gpu_arena_trim();
}

/* Milliseconds since the console started (the am message lines). */
static uint64_t uptime_ms(void)
{
    return armTicksToNs(armGetSystemTick()) / 1000000ull;
}

/* The game went to the background (HOME or another applet in front): the
   frames since the last frame pacing summary are summed up now, so a run
   ended from HOME still logs its last stretch. On the graphics service
   thread, and only when its mailbox is free. */
static void focus_changed(int focus)
{
    if (focus != 1) {
        o2n_refresh_restore("focus lost"); /* P3R fork (sf77) */
    }
    uint32_t op;
    if (focus != 3 || !o2n_gfx_service_handle() || o2n_gfx_busy(&op)) {
        return;
    }
    uint32_t rc = o2n_gfx_run(o2n_nvn_window_flush, NULL, 20000);
    if (rc) {
        O2N_INFO("frame pacing: no summary of the last frames (0x%x)", rc);
    }
}

uint32_t g_o2n_once_files;

/* P3R fork (7.32), the menu's row Quick start. The title knows two ways to begin: with the notices, the network's question, the logos and the opening, or, when one comes back to it out of the game, at "press any button". A byte of the
   game's says which, and the branch on it is left out. Found by the two words, which stand together once in the program; 1: changed, 2: it could be. */
extern volatile uint32_t g_o2n_quick;
static void quick_put(const O2nModuleLayout *ml, bool on)
{
    uint8_t *const img = (uint8_t *)(uintptr_t)(g_b.src + ml->offset);
    uint32_t at = 0, n = 0;
    for (uint32_t i = 0; i + 8u <= ml->hdr.seg[0].size; i += 4u) {
        if (o2n_rd32(img + i) == 0x39474408u /* ldrb w8, [x0, #0x1d1] */ && o2n_rd32(img + i + 4u) == 0x34000308u /* cbz w8 */) {
            at = i + 4u;
            n++;
        }
    }
    if (n != 1u) {
        O2N_ERR("%-8s quick start: the title's first step is not where it was (%u places)", ml->name, n);
        return;
    }
    g_o2n_quick = on ? 1u : 2u;
    if (on) {
        o2n_wr32(img + at, 0xd503201fu);
        O2N_INFO("%-8s the title begins at once (Quick start, +0x%x)", ml->name, at);
    }
}

/* P3R fork (7.32): a title that was built with one language of voices holds a file that says so beside its archives, and the other one is not in them: the game is not to ask for it, whatever its settings
   say. One function sets the language (w0: the English ones). It keeps w0 on its stack, and has jumps to the very next instruction: that is room enough to say it ourselves. */
static void voices_put(const O2nModuleLayout *ml)
{
    uint32_t files = 0, at = 0, n = 0;
    const O2nTitleFile *const f = o2n_title_files(true, &files);
    int want = -1;
    for (uint32_t i = 0; f && i < files; i++) {
        want = strcmp(f[i].path, "voices-en") == 0 ? 1 : strcmp(f[i].path, "voices-ja") == 0 ? 0 : want;
    }
    if (want < 0) {
        return;
    }
    enum { KEEP = 0x381fe3a0, TAKE = 0x385fe3a9, ON = 0x14000001 }; /* sturb w0, [x29, #-2]; ldurb w9, [x29, #-2]; b to the next */
    uint8_t *const img = (uint8_t *)(uintptr_t)(g_b.src + ml->offset);
    for (uint32_t i = 0; i + 76u <= ml->hdr.seg[0].size; i += 4u) {
        if (o2n_rd32(img + i) == (uint32_t)KEEP && o2n_rd32(img + i + 12u) == 0x370000c8u /* tbnz w8, #0 */ && o2n_rd32(img + i + 16u) == (uint32_t)ON &&
            o2n_rd32(img + i + 44u) == (uint32_t)TAKE && o2n_rd32(img + i + 72u) == (uint32_t)ON) {
            at = i;
            n++;
        }
    }
    if (n != 1u) {
        O2N_ERR("%-8s voices: the function that sets their language is not where it was (%u places)", ml->name, n);
        return;
    }
    if (want) {
        o2n_wr32(img + at, 0x52800020u);       /* mov w0, #1 */
        o2n_wr32(img + at + 16u, (uint32_t)KEEP);
        o2n_wr32(img + at + 44u, 0x2a0003e9u); /* mov w9, w0 */
        o2n_wr32(img + at + 72u, (uint32_t)KEEP);
    } else {
        o2n_wr32(img + at, 0x381fe3bfu);       /* sturb wzr, [x29, #-2] */
    }
    O2N_INFO("%-8s the title has only the %s voices (+0x%x)", ml->name, want ? "English" : "Japanese", at);
}

/* P3R fork (7.32): what sounds.c wraps and calls, all by the names the game's program has for it. Nothing is touched unless all of it is there. */
static void sounds_put(const O2nModuleLayout *ml, O2nRewriteTarget *t)
{
    uint8_t *const img = (uint8_t *)(uintptr_t)(g_b.src + ml->offset);
    static uint64_t off[40];
    uint32_t n;
    const O2nSoundSym *const s = o2n_sounds_syms(&n);
    for (uint32_t i = 0; i < n && i < sizeof(off) / sizeof(off[0]); i++) {
        off[i] = s[i].object ? o2n_hook_find_object(img, ml->size, &ml->hdr, s[i].name) : o2n_hook_find(img, ml->size, &ml->hdr, s[i].name);
        if (!off[i]) {
            O2N_ERR("%-8s sounds of mods: the game has no %s; they are not played", ml->name, s[i].name);
            return;
        }
    }
    const char *const other = o2n_sounds_look(img, ml->hdr.seg[0].size, off);
    if (other) {
        O2N_ERR("%-8s sounds of mods: %s is not where it was; they are not played", ml->name, other);
        return;
    }
    for (uint32_t i = 0; i < n; i++) {
        if (s[i].at && !s[i].target) {
            *s[i].at = g_b.dst + ml->offset + off[i];
        }
    }
    for (uint32_t i = 0; i < n; i++) {
        char why[96] = "";
        const uint32_t first = o2n_rd32(img + off[i]);
        bool ok = true;
        if (s[i].target && (first & 0xFC000000u) == 0x14000000u) { /* nothing but a jump to where it lies */
            *s[i].at = g_b.dst + ml->offset + off[i] + (uint64_t)((int64_t)((uint64_t)first << 38) >> 36);
            ok = o2n_hook_install_at(img, ml->hdr.seg[0].size, g_b.dst + ml->offset, t, off[i], 0, s[i].target, why, sizeof(why));
        } else if (s[i].target) {
            ok = o2n_hook_install_wrap_at(img, ml->hdr.seg[0].size, g_b.dst + ml->offset, t, off[i], s[i].target, s[i].at, why, sizeof(why));
        }
        if (!ok) {
            O2N_ERR("%-8s sounds of mods: %s: %s; they are not played", ml->name, s[i].name, why);
            return; /* those before it only hand on what they are asked */
        }
    }
    g_b.sounds = true;
    char why[96] = "it is not where it was";
    uint64_t own = 0;
    const uint64_t battle = o2n_sounds_battle(img, ml->hdr.seg[0].size);
    if (battle && o2n_hook_install_wrap_at(img, ml->hdr.seg[0].size, g_b.dst + ml->offset, t, battle, o2n_sounds_battle_target(), &own, why, sizeof(why))) {
        o2n_sounds_battle_ready(img, g_b.dst + ml->offset, battle, own);
    } else {
        O2N_ERR("%-8s sounds of mods: the call for a battle's song: %s; battles keep the game's songs", ml->name, why);
    }
    O2N_INFO("%-8s mods may play sounds of their own", ml->name);
}

/* P3R fork (7.32): films of mods in the library's own old kind get their colours in the order the game goes by (films.c). */
static void films_put(const O2nModuleLayout *ml, O2nRewriteTarget *t)
{
    uint8_t *const img = (uint8_t *)(uintptr_t)(g_b.src + ml->offset);
    const uint64_t off = o2n_hook_find(img, ml->size, &ml->hdr, O2N_FILMS_REFER);
    char why[96] = "the game has none";
    uint64_t own = 0;
    if (off && o2n_hook_install_wrap_at(img, ml->hdr.seg[0].size, g_b.dst + ml->offset, t, off, o2n_films_target(), &own, why, sizeof(why))) {
        o2n_films_ready(own);
    } else {
        O2N_ERR("%-8s films of mods: %s: %s; some may come out violet", ml->name, O2N_FILMS_REFER, why);
    }
}

int o2n_boot(const O2nConfig *cfg, const O2nGameInfo *gi, const char *game,
             const O2nBootHooks *hooks, char *err, size_t errsz)
{
    char path[O2N_PATH_MAX + 32], log_path[O2N_PATH_MAX];
    uint32_t rc;
    memset(&g_b, 0, sizeof(g_b));
    err[0] = 0;
    if (!envIsNso()) {
        /* Under hbloader the heap and the NPDM belong to the host process. */
        snprintf(err, errsz, "the runtime needs the game's installed NSP (this is the NRO build)");
        return -1;
    }

    mkdir(O2N_SD_ROOT, 0777);
    mkdir(O2N_LOG_DIR, 0777);
    /* The game's own log folder; the shared one if it cannot be made. */
    o2n_log_set_dir(game);
    snprintf(log_path, sizeof(log_path), "%s/last.log", o2n_log_dir());
    /* log_level off: no last.log (the earlier logs stay as they are); the
       one-line summary for the settings app is still written. */
    if (cfg->log_level != O2N_LOG_OFF && !o2n_logfile_open(log_path)) {
        snprintf(err, errsz, "cannot create %s", log_path);
        return -1;
    }
    o2n_log_set_level(cfg->log_level);
    o2n_logfile_set_mirror(hooks ? hooks->print : NULL);
    log_header(cfg, game, gi->name);
    o2n_logfile_pump();

    /* 1. Self-test. */
    if (o2n_selftest(err, errsz) != 0) {
        o2n_summary_write("Self-test failed; see last.log.");
        o2n_logfile_close();
        return -1;
    }
    if (cfg->boot_stop == O2N_STOP_SELFTEST) {
        o2n_summary_write("Self-test passed (boot_stop = selftest).");
        o2n_logfile_close();
        return 0;
    }

    /* 2. Dump and NPDM. */
    if (gi->patch_bad) {
        FAIL("%s line %u: %u patch line(s) are malformed or over the limit of %u", O2N_GAME_INFO_NAME,
             gi->patch_bad_line, gi->patch_bad, O2N_PATCH_MAX);
    }
    if (gi->option_bad_line) {
        FAIL("%s line %u: an option must be 'option = <name> on|off <label>' (name: letters, "
             "digits, '_', one ':' between a group and a value, under %u bytes; label under %u "
             "bytes; at most %u, each once; one member of a group on by default at most); a "
             "patch's @<name>, 'note = <name> <text>' (under %u bytes, once per option) and "
             "'upscale = <group>' (once) must name an option or group declared above",
             O2N_GAME_INFO_NAME, gi->option_bad_line, O2N_OPTION_NAME_MAX, O2N_OPTION_LABEL_MAX,
             O2N_OPTION_MAX, O2N_OPTION_NOTE_MAX);
    }
    if (gi->patch_count) {
        O2N_INFO("%u profile patch(es) in %s", gi->patch_count, O2N_GAME_INFO_NAME);
    }
    if (gi->code_bad_line) {
        FAIL("%s line %u: a code line must be 'code = cave+0x<offset> <word> ...' (0x<hex> or "
             "b:/bl:<module>+0x<offset>, at most %u words, inside the cave, each word once; at "
             "most %u branches in all)",
             O2N_GAME_INFO_NAME, gi->code_bad_line, O2N_CODE_LINE_WORDS, O2N_CODE_BRANCH_MAX);
    }
    {
        int clash = o2n_code_clash(&gi->code, gi->patch, gi->patch_count);
        if (clash >= 0) {
            FAIL("%s: patch cave+0x%x: a code line sets that word too", O2N_GAME_INFO_NAME,
                 gi->patch[clash].offset);
        }
    }
    if (gi->gone_line) {
        const char *why = "";
        const char *key = o2n_config_gone(gi->gone_key, &why);
        FAIL("%s line %u: %s is gone: %s; remove the line from the profile and upload it again",
             O2N_GAME_INFO_NAME, gi->gone_line, key, why);
    }
    if (gi->size_old_line) {
        FAIL("%s line %u: size lines are gone: render sizes are settings now (render, "
             "upscaling, dynamic, dynamic_floor); remove the size lines and their options "
             "from the profile and upload it again",
             O2N_GAME_INFO_NAME, gi->size_old_line);
    }
    if (gi->scene_bad_line) {
        FAIL("%s line %u: size_step must be '<width>x<height>' (1..512, once), scene_aim "
             "a percent (50..100, once) and scene_size "
             "'<module>+0x<offset> 0x<old word> 0x<new word> fixed|dyn|fps[f]|handheld.w|"
             "handheld.h|docked.w|docked.h[f][-<rank>/<ranks>] [note]' (a movz shifted by 0, "
             "or by 16 with f, or 0 for a data word; at most %u)",
             O2N_GAME_INFO_NAME, gi->scene_bad_line, O2N_SCENE_SITE_MAX);
    }
    for (uint32_t k = 0; k < gi->option_count; k++) {
        bool chosen;
        bool on = o2n_option_on(gi, cfg, k, &chosen);
        uint32_t n = 0;
        for (uint32_t i = 0; i < gi->patch_count; i++) {
            n += gi->patch[i].option == k + 1;
        }
        O2N_INFO("option %s: %s (%s), %u patch(es): %s", gi->option[k].name, on ? "on" : "off",
                 chosen ? "settings" : "default", n, gi->option[k].label);
    }
    if (gi->romfs_hide_bad_line) {
        FAIL("%s line %u: romfs_hide must be a path relative to the romfs folder ('dir/file', "
             "no leading or trailing '/', no '.' or '..'), under %u bytes, at most %u lines",
             O2N_GAME_INFO_NAME, gi->romfs_hide_bad_line, O2N_ROMFS_HIDE_LEN, O2N_ROMFS_HIDE_MAX);
    }
    if (gi->language_bad_line) {
        FAIL("%s line %u: language must be a language code such as en-US (letters, digits "
             "and '-', at most 7 bytes)",
             O2N_GAME_INFO_NAME, gi->language_bad_line);
    }
    if (gi->game_log_bad_line) {
        FAIL("%s line %u: game_log must be '<module>+0x<offset> 0x<first word> [note]' (at most "
             "%u lines)",
             O2N_GAME_INFO_NAME, gi->game_log_bad_line, O2N_GAME_LOG_MAX);
    }
    if (gi->probe_bad_line) {
        FAIL("%s line %u: probe must be '<module>+0x<offset> 0x<word there> [note]' (at most "
             "%u lines)",
             O2N_GAME_INFO_NAME, gi->probe_bad_line, O2N_PROBE_MAX);
    }
    if (gi->probe_if_bad_line) {
        FAIL("%s line %u: probe_if must be '<module>+0x<offset> <register><steps>[&0x<mask>] "
             "<== != >= <> 0x<value>' (at most %u lines)",
             O2N_GAME_INFO_NAME, gi->probe_if_bad_line, O2N_PROBE_MAX);
    }
    for (uint32_t i = 0; i < gi->probe_if_count; i++) {
        const O2nPeekCond *c = &gi->probe_if[i];
        bool found = false;
        for (uint32_t k = 0; k < gi->probe_count && !found; k++) {
            found = strcmp(gi->probe[k].module, c->at.module) == 0 &&
                    gi->probe[k].offset == c->at.offset;
        }
        if (!found) {
            FAIL("%s: probe_if %s+0x%x has no probe line at that place", O2N_GAME_INFO_NAME,
                 c->at.module, c->at.offset);
        }
    }
    if (gi->present_gate_bad_line) {
        FAIL("%s line %u: present_gate must be '<module>+0x<offset> 0x<word there> w<n> [note]' "
             "(one line)",
             O2N_GAME_INFO_NAME, gi->present_gate_bad_line);
    }
    if (gi->present_gate_keep_bad_line) {
        FAIL("%s line %u: present_gate_keep must list 16-digit compute shader keys (at most %u "
             "in all) and needs a present_gate line",
             O2N_GAME_INFO_NAME, gi->present_gate_keep_bad_line, O2N_PGATE_KEEP_MAX);
    }
    if (gi->frame_steps_bad_line) {
        FAIL("%s line %u: frame_steps must be '<module>+0x<offset> 0x<word there> x<n> [max<k>] "
             "[note]' with x0 to x15 and k 1 to %u (one line)",
             O2N_GAME_INFO_NAME, gi->frame_steps_bad_line, O2N_PGATE_KMAX);
    }
    if (gi->scene_gpu_time_bad_line) {
        FAIL("%s line %u: scene_gpu_time must be '<module>+0x<offset> 0x<word there> x<n> "
             "[over <p>/<n> under <p>/<n> hold <p>] [note]' with x0 to x15, under < hold < "
             "over (one line)",
             O2N_GAME_INFO_NAME, gi->scene_gpu_time_bad_line);
    }
    /* The probe veneers: the probes, then the present gate, the scene GPU
       time hook and the frame steps hook. */
    memcpy(g_probes, gi->probe, gi->probe_count * sizeof(g_probes[0]));
    g_probe_n = gi->probe_count;
    g_gate_slot = O2N_PROBE_SLOTS;
    g_load_slot = O2N_PROBE_SLOTS;
    g_steps_slot = O2N_PROBE_SLOTS;
    if (gi->has_present_gate) {
        g_probes[g_probe_n] = gi->present_gate;
        g_gate_slot = g_probe_n++;
    }
    if (gi->has_scene_gpu_time) {
        g_probes[g_probe_n] = gi->scene_gpu_time;
        g_load_slot = g_probe_n++;
    }
    if (gi->has_frame_steps) {
        g_probes[g_probe_n] = gi->frame_steps;
        g_steps_slot = g_probe_n++;
    }
    if (gi->nvn_discard_bad_line) {
        FAIL("%s line %u: nvn_discard_pool must be a pool slot, 1 to 7",
             O2N_GAME_INFO_NAME, gi->nvn_discard_bad_line);
    }
    if (gi->texture_size_bad_line) {
        FAIL("%s line %u: texture_size must be full, 2048, 1024, 512, 256 or 128",
             O2N_GAME_INFO_NAME, gi->texture_size_bad_line);
    }
    if (gi->render_bad_line) {
        FAIL("%s line %u: render must be <width>x<height>, each 16 to 4096", O2N_GAME_INFO_NAME,
             gi->render_bad_line);
    }
    if (gi->floor_bad_line) {
        FAIL("%s line %u: dynamic_floor must be <width>x<height>, each 16 to 4096",
             O2N_GAME_INFO_NAME, gi->floor_bad_line);
    }
    if (gi->max_aniso_bad_line) {
        FAIL("%s line %u: gpu_max_anisotropy must be 1, 2, 4, 8 or 16", O2N_GAME_INFO_NAME,
             gi->max_aniso_bad_line);
    }
    if (gi->scene_fxaa_bad_line) {
        FAIL("%s line %u: scene_fxaa must be one line, [@<option>] on, its option declared above",
             O2N_GAME_INFO_NAME, gi->scene_fxaa_bad_line);
    }
    if (gi->barrier_l2_bad_line) {
        FAIL("%s line %u: gpu_barrier_l2 must be on, off or alternate", O2N_GAME_INFO_NAME,
             gi->barrier_l2_bad_line);
    }
    if (gi->barrier_elide_bad_line) {
        FAIL("%s line %u: gpu_barrier_elide must be off, on or alternate", O2N_GAME_INFO_NAME,
             gi->barrier_elide_bad_line);
    }
    if (gi->barrier_merge_bad_line) {
        FAIL("%s line %u: gpu_barrier_merge must be off, on or alternate", O2N_GAME_INFO_NAME,
             gi->barrier_merge_bad_line);
    }
    if (gi->lod_bias_aniso_bad_line) {
        FAIL("%s line %u: gpu_lod_bias_aniso must be a number from -4.00 to 4.00", O2N_GAME_INFO_NAME,
             gi->lod_bias_aniso_bad_line);
    }
    if (gi->game_core3_bad_line) {
        FAIL("%s line %u: game_core3 must be on, off, or workers with an optional priority (1 to 63)", O2N_GAME_INFO_NAME,
             gi->game_core3_bad_line);
    }
    if (gi->sync_cb_fence_bad_line) {
        FAIL("%s line %u: gpu_sync_cb_fence must be off, on or alternate", O2N_GAME_INFO_NAME,
             gi->sync_cb_fence_bad_line);
    }
    if (gi->ubo_snap_bad_line) {
        FAIL("%s line %u: gpu_ubo_snap must be off, check, fix or redirect", O2N_GAME_INFO_NAME,
             gi->ubo_snap_bad_line);
    }
    if (gi->fs_split_bad_line) {
        FAIL("%s line %u: gpu_fs_split must be off, on or alternate", O2N_GAME_INFO_NAME, gi->fs_split_bad_line);
    }
    if (gi->vs_probe_bad_line) {
        FAIL("%s line %u: gpu_vs_probe must be off, on, alternate, split or check", O2N_GAME_INFO_NAME,
             gi->vs_probe_bad_line);
    }
    if (gi->dither_skip_bad_line) {
        FAIL("%s line %u: gpu_dither_skip must be off, on or alternate", O2N_GAME_INFO_NAME,
             gi->dither_skip_bad_line);
    }
    if (gi->vtg_test_bad_line) {
        FAIL("%s line %u: gpu_vtg_test must be two present numbers a b (b 0 or after a)", O2N_GAME_INFO_NAME,
             gi->vtg_test_bad_line);
    }
    if (gi->cuts_bad_line) {
        FAIL("%s line %u: gpu_cuts must be off, velocity, hulls, both or cycle", O2N_GAME_INFO_NAME, gi->cuts_bad_line);
    }
    if (gi->ilist_bad_line) {
        FAIL("%s line %u: gpu_ilist must be off, a, b or cycle", O2N_GAME_INFO_NAME, gi->ilist_bad_line);
    }
    if (gi->overlap_census_bad_line) {
        FAIL("%s line %u: gpu_overlap_census must be off or on", O2N_GAME_INFO_NAME, gi->overlap_census_bad_line);
    }
    if (gi->kind_cache_bad_line) {
        FAIL("%s line %u: gpu_kind_cache must be on or off", O2N_GAME_INFO_NAME, gi->kind_cache_bad_line);
    }
    if (gi->texinit_post_bad_line) {
        FAIL("%s line %u: gpu_texinit_post must be off, on, alternate, loaded or check", O2N_GAME_INFO_NAME,
             gi->texinit_post_bad_line);
    }
    if (gi->rec_copy_bad_line) {
        FAIL("%s line %u: gpu_rec_copy must be off, on or alternate", O2N_GAME_INFO_NAME, gi->rec_copy_bad_line);
    }
    if (gi->rec_mirror_bad_line) {
        FAIL("%s line %u: gpu_rec_mirror must be off, on or alternate", O2N_GAME_INFO_NAME, gi->rec_mirror_bad_line);
    }
    if (gi->draw_stats_bad_line) {
        FAIL("%s line %u: gpu_draw_stats must be on or off", O2N_GAME_INFO_NAME, gi->draw_stats_bad_line);
    }
    if (gi->present_direct_bad_line) {
        FAIL("%s line %u: gpu_present_direct must be off, on or alternate", O2N_GAME_INFO_NAME,
             gi->present_direct_bad_line);
    }
    if (gi->texinit_early_bad_line) {
        FAIL("%s line %u: gpu_texinit_early must be off, on or alternate", O2N_GAME_INFO_NAME,
             gi->texinit_early_bad_line);
    }
    if (gi->tlv_half_bad_line) {
        FAIL("%s line %u: gpu_tlv_half must be off, on, alternate or loaded", O2N_GAME_INFO_NAME, gi->tlv_half_bad_line);
    }
    if (gi->ring_mib_bad_line) {
        FAIL("%s line %u: gpu_ring_mib must be 0 or 4 to 16", O2N_GAME_INFO_NAME, gi->ring_mib_bad_line);
    }
    if (gi->burst_bad_line) {
        FAIL("%s line %u: gpu_burst must be 0 or 2 to 8", O2N_GAME_INFO_NAME, gi->burst_bad_line);
    }
    if (gi->fs_ubo_bad_line) {
        FAIL("%s line %u: gpu_fs_ubo must be off, on or alternate", O2N_GAME_INFO_NAME, gi->fs_ubo_bad_line);
    }
    if (gi->slist_bad_line) {
        FAIL("%s line %u: gpu_slist must be off, on or alternate", O2N_GAME_INFO_NAME, gi->slist_bad_line);
    }
    if (gi->taau4_bad_line) {
        FAIL("%s line %u: gpu_taau4 must be off, on or v5", O2N_GAME_INFO_NAME, gi->taau4_bad_line);
    }
    if (gi->present_nearest_bad_line) {
        FAIL("%s line %u: gpu_present_nearest must be off, on or alternate", O2N_GAME_INFO_NAME,
             gi->present_nearest_bad_line);
    }
    if (gi->vs_set_bad_line) {
        FAIL("%s line %u: gpu_vs_set must be off, on or alternate", O2N_GAME_INFO_NAME, gi->vs_set_bad_line);
    }
    if (gi->fs_set_bad_line) {
        FAIL("%s line %u: gpu_fs_set must be off, a, b or cycle", O2N_GAME_INFO_NAME, gi->fs_set_bad_line);
    }
    if (gi->equal_bias_bad_line) {
        FAIL("%s line %u: gpu_equal_bias must be off, on or alternate", O2N_GAME_INFO_NAME, gi->equal_bias_bad_line);
    }
    if (gi->split_idle_bad_line) {
        FAIL("%s line %u: gpu_split_idle must be off, on, alternate, only or only_alternate", O2N_GAME_INFO_NAME, gi->split_idle_bad_line);
    }
    if (gi->fps_adaptive_down_bad_line) {
        FAIL("%s line %u: fps_adaptive_down must be 0 or 33.4 to 60 milliseconds", O2N_GAME_INFO_NAME,
             gi->fps_adaptive_down_bad_line);
    }
    if (gi->port_menu_bad_line) {
        FAIL("%s line %u: port_menu must be off or on", O2N_GAME_INFO_NAME, gi->port_menu_bad_line);
    }
    if (gi->screen_meter_bad_line) {
        FAIL("%s line %u: screen_meter must be off or on", O2N_GAME_INFO_NAME, gi->screen_meter_bad_line);
    }
    if (gi->engine_slack_bad_line) {
        FAIL("%s line %u: engine_slack must be '<hex offset in main, a multiple of 8> <least ms> <most ms>' with 0 <= least "
             "< most <= 60, then optionally alternate",
             O2N_GAME_INFO_NAME, gi->engine_slack_bad_line);
    }
    if (gi->engine_sync_bad_line) {
        FAIL("%s line %u: engine_sync must be '<hex offset in main, a multiple of 8>'", O2N_GAME_INFO_NAME,
             gi->engine_sync_bad_line);
    }
    if (gi->texture_pool_bad_line) {
        FAIL("%s line %u: texture_pool must be three hex offsets in main (multiples of 8), then the least and the most MB (64 "
             "to 4096) and the MB to keep free (to 1024)", O2N_GAME_INFO_NAME, gi->texture_pool_bad_line);
    }
    if (gi->texture_boost_bad_line || (gi->texture_boost_at && !gi->texture_pool_at[0])) { /* (sf527) */
        FAIL("%s line %u: texture_boost must be a hex offset in main (a multiple of 8) and 100 to 1600 per cent, beside texture_pool", O2N_GAME_INFO_NAME,
             gi->texture_boost_bad_line);
    }
    if (gi->stubs_bad_line) { /* (7.32) */
        FAIL("%s line %u: shader_stubs must be <module>+0x<offset> 0x<word there> and two offsets in the same module", O2N_GAME_INFO_NAME, gi->stubs_bad_line);
    }
    if (gi->unpack_bad_line) { /* (sf544) */
        FAIL("%s line %u: fast_unlock and fast_unpack must be <module>+0x<offset> 0x<word there>", O2N_GAME_INFO_NAME, gi->unpack_bad_line);
    }
    if (gi->fast_loads_bad_line || (gi->fast_loads_at[0] && !gi->texture_pool_at[0])) { /* (sf540) */
        FAIL("%s line %u: fast_loads must be two hex offsets in main (multiples of 4), beside texture_pool", O2N_GAME_INFO_NAME, gi->fast_loads_bad_line);
    }
    if (gi->hook_spare_bad_line) {
        FAIL("%s line %u: hook_spare must be <module>+0x<offset, a multiple of 8> 0x00000000 <words, 6 to 1024>", O2N_GAME_INFO_NAME,
             gi->hook_spare_bad_line);
    }
    if (gi->heap_blocks_bad_line) {
        FAIL("%s line %u: heap_blocks must be off or the MiB that stay free, 32 to 1024", O2N_GAME_INFO_NAME, gi->heap_blocks_bad_line);
    }
    g_o2n_heap_blocks = gi->heap_blocks;
    if (gi->code_blocks_bad_line) {
        FAIL("%s line %u: code_blocks must be on or off", O2N_GAME_INFO_NAME, gi->code_blocks_bad_line);
    }
    if (gi->bind_fast_bad_line) {
        FAIL("%s line %u: bind_fast must be off, loaded or on", O2N_GAME_INFO_NAME, gi->bind_fast_bad_line);
    }
    if (gi->anim_work_bad_line) {
        FAIL("%s line %u: anim_work must be off, loaded or on", O2N_GAME_INFO_NAME, gi->anim_work_bad_line);
    }
    if (gi->gpu_cut_bad_line) {
        FAIL("%s line %u: gpu_cut must be off, early or any", O2N_GAME_INFO_NAME, gi->gpu_cut_bad_line);
    }
    if (gi->rhi_keep_bad_line) {
        FAIL("%s line %u: rhi_keep must be off, loaded or on", O2N_GAME_INFO_NAME, gi->rhi_keep_bad_line);
    }
    if (gi->menu_hold_bad_line) {
        FAIL("%s line %u: menu_hold must be off, on or loaded", O2N_GAME_INFO_NAME, gi->menu_hold_bad_line);
    }
    if (gi->rt_chain_bad_line) {
        FAIL("%s line %u: rt_chain must be off, loaded or on", O2N_GAME_INFO_NAME, gi->rt_chain_bad_line);
    }
    if (gi->res_rule_bad_line) {
        FAIL("%s line %u: res_rule must be off, on or loaded", O2N_GAME_INFO_NAME, gi->res_rule_bad_line);
    }
    if (gi->game_fast_bad_line) {
        FAIL("%s line %u: game_fast must be off, loaded or on", O2N_GAME_INFO_NAME, gi->game_fast_bad_line);
    }
    if (gi->anim_fast_bad_line) {
        FAIL("%s line %u: anim_fast must be off, loaded or on", O2N_GAME_INFO_NAME, gi->anim_fast_bad_line);
    }
    if (gi->page_cache_bad_line) {
        FAIL("%s line %u: page_cache must be off, or on, <module>+0x<offset> 0x<word there>, 0x<offset of the function that gives "
             "pages back> and the MiB to keep free (16 to 512)", O2N_GAME_INFO_NAME, gi->page_cache_bad_line);
    }
    if (gi->engine_sync_at && !gi->engine_slack_at) {
        FAIL("%s: engine_sync needs an engine_slack line (its step goes by the slack's state)", O2N_GAME_INFO_NAME);
    }
    if (gi->velocity_bias_bad_line) {
        FAIL("%s line %u: gpu_velocity_bias must be off, on or alternate, then optionally a constant (0 to 65536) and a "
             "slope (0 to 64)",
             O2N_GAME_INFO_NAME, gi->velocity_bias_bad_line);
    }
    if (gi->rawcap_bad_line) {
        FAIL("%s line %u: gpu_rawcap must be 0 or 2 to 32 frames, then optionally 0 or 1", O2N_GAME_INFO_NAME,
             gi->rawcap_bad_line);
    }
    if (gi->gpu_bench_bad_line) {
        FAIL("%s line %u: gpu_bench must be off or fp16", O2N_GAME_INFO_NAME, gi->gpu_bench_bad_line);
    }
    if (gi->sun_cache_bad_line) {
        FAIL("%s line %u: gpu_sun_cache must be off, or on, loaded or probe and <module>+0x<offset> 0x<word there>", O2N_GAME_INFO_NAME,
             gi->sun_cache_bad_line);
    }
    if (gi->sun_cull_bad_line) {
        FAIL("%s line %u: gpu_sun_cull must be off, or on or loaded and <module>+0x<offset> 0x<word there> 0x<table's offset>",
             O2N_GAME_INFO_NAME, gi->sun_cull_bad_line);
    }
    if (gi->pacing_bad_line) {
        FAIL("%s line %u: pacing must be off, or on or loaded, <module>+0x<offset> 0x<word there>, 0x<the engine's switch for a fixed step> "
             "0x<its fixed step, a multiple of 8>", O2N_GAME_INFO_NAME, gi->pacing_bad_line);
    }
    if (gi->pacing_ui_bad_line) {
        FAIL("%s line %u: pacing_ui must be <module>+0x<offset> 0x<word there>", O2N_GAME_INFO_NAME, gi->pacing_ui_bad_line);
    }
    if (gi->previous_pose_bad_line) {
        FAIL("%s line %u: previous_pose must be off, or on or loaded and <module>+0x<offset> 0x<word there> twice", O2N_GAME_INFO_NAME,
             gi->previous_pose_bad_line);
    }
    if (gi->nav_behind_bad_line) {
        FAIL("%s line %u: nav_behind must be <module>+0x<offset> 0x<word there>", O2N_GAME_INFO_NAME, gi->nav_behind_bad_line);
    }
    if (gi->targets_floor_bad_line) {
        FAIL("%s line %u: targets_floor must be <module>+0x<offset> 0x<word there>", O2N_GAME_INFO_NAME, gi->targets_floor_bad_line);
    }
    if (gi->objects_bad_line) {
        FAIL("%s line %u: objects must be <module>+0x<offset> 0x<word there>", O2N_GAME_INFO_NAME, gi->objects_bad_line);
    }
    if (gi->cheats_bad_line) {
        FAIL("%s line %u: cheats must be <module>+0x<offset> 0x<word there>", O2N_GAME_INFO_NAME, gi->cheats_bad_line);
    }
    if (gi->keep_targets_bad_line) {
        FAIL("%s line %u: keep_targets must be <module>+0x<offset> 0x<word there>", O2N_GAME_INFO_NAME, gi->keep_targets_bad_line);
    }
    if (gi->camera_step_bad_line) {
        FAIL("%s line %u: camera_step must be <module>+0x<offset> 0x<word there>, up to three times", O2N_GAME_INFO_NAME, gi->camera_step_bad_line);
    }
    if (gi->collect_calm_bad_line) {
        FAIL("%s line %u: collect_calm must be on or loaded, <module>+0x<offset> 0x<word there> twice, 0x<the time between two>, and up to 8 callers, 0x<offset>:now or :soon", O2N_GAME_INFO_NAME,
             gi->collect_calm_bad_line);
    }
    if (gi->tiled_data_bad_line) {
        FAIL("%s line %u: tiled_data must be init or use", O2N_GAME_INFO_NAME, gi->tiled_data_bad_line);
    }
    if (gi->menu_blur_bad_line) {
        FAIL("%s line %u: gpu_menu_blur must be off, on or loaded", O2N_GAME_INFO_NAME, gi->menu_blur_bad_line);
    }
    if (gi->unseen_bad_line) {
        FAIL("%s line %u: gpu_unseen must be off, on or loaded", O2N_GAME_INFO_NAME, gi->unseen_bad_line);
    }
    if (gi->fig_even_bad_line) {
        FAIL("%s line %u: gpu_fig_even must be off, on or loaded", O2N_GAME_INFO_NAME, gi->fig_even_bad_line);
    }
    if (gi->ui_even_bad_line) {
        FAIL("%s line %u: gpu_ui_even must be off, on or loaded", O2N_GAME_INFO_NAME, gi->ui_even_bad_line);
    }
    if (gi->lamp_keep_bad_line) {
        FAIL("%s line %u: gpu_lamp_keep must be off, on, loaded or check", O2N_GAME_INFO_NAME, gi->lamp_keep_bad_line);
    }
    if (gi->skin_cull_bad_line) {
        FAIL("%s line %u: gpu_skin_cull must be off, on or loaded", O2N_GAME_INFO_NAME, gi->skin_cull_bad_line);
    }
    if (gi->shader_warm_bad_line) {
        FAIL("%s line %u: gpu_shader_warm must be on, off or blank", O2N_GAME_INFO_NAME, gi->shader_warm_bad_line);
    }
    if (gi->lean_bad_line) {
        FAIL("%s line %u: gpu_lean must be off, on or loaded", O2N_GAME_INFO_NAME, gi->lean_bad_line);
    }
    if (gi->sun_late_bad_line) {
        FAIL("%s line %u: gpu_sun_late must be off, on or loaded", O2N_GAME_INFO_NAME, gi->sun_late_bad_line);
    }
    if (gi->late_prepass_bad_line) {
        FAIL("%s line %u: gpu_late_prepass must be off, on or loaded", O2N_GAME_INFO_NAME, gi->late_prepass_bad_line);
    }
    if (gi->box_ask_bad_line) {
        FAIL("%s line %u: gpu_box_ask must be off, on or loaded", O2N_GAME_INFO_NAME, gi->box_ask_bad_line);
    }
    if (gi->volumes_bad_line) {
        FAIL("%s line %u: gpu_volumes must be off, on, loaded or count", O2N_GAME_INFO_NAME, gi->volumes_bad_line);
    }
    if (gi->sun_ask_bad_line) {
        FAIL("%s line %u: gpu_sun_ask must be off, on, loaded or count", O2N_GAME_INFO_NAME, gi->sun_ask_bad_line);
    }
    if (gi->marks_bad_line) {
        FAIL("%s line %u: gpu_marks must be off, on, loaded or count", O2N_GAME_INFO_NAME, gi->marks_bad_line);
    }
    if (gi->portrait_bad_line) {
        FAIL("%s line %u: gpu_portrait must be off, on or loaded", O2N_GAME_INFO_NAME, gi->portrait_bad_line);
    }
    if (gi->lights_bad_line) {
        FAIL("%s line %u: gpu_lights must be off, on or loaded", O2N_GAME_INFO_NAME, gi->lights_bad_line);
    }
    if (gi->menu_lean_bad_line) {
        FAIL("%s line %u: gpu_menu_lean must be off, on or loaded", O2N_GAME_INFO_NAME, gi->menu_lean_bad_line);
    }
    if (gi->lamp_join_bad_line) {
        FAIL("%s line %u: gpu_lamp_join must be off, on or loaded", O2N_GAME_INFO_NAME, gi->lamp_join_bad_line);
    }
    if (gi->fs_mat_bad_line) {
        FAIL("%s line %u: gpu_fs_mat must be off, on or loaded", O2N_GAME_INFO_NAME, gi->fs_mat_bad_line);
    }
    if (gi->own_comp_bad_line) {
        FAIL("%s line %u: gpu_own_compression must be off, on or 1 to 15", O2N_GAME_INFO_NAME, gi->own_comp_bad_line);
    }
    if (gi->own_lean_bad_line) {
        FAIL("%s line %u: gpu_own_lean must be off, on or loaded", O2N_GAME_INFO_NAME, gi->own_lean_bad_line);
    }
    if (gi->plate_bad_line) {
        FAIL("%s line %u: gpu_plate must be off, on or loaded", O2N_GAME_INFO_NAME, gi->plate_bad_line);
    }
    if (gi->box_blur_bad_line) {
        FAIL("%s line %u: gpu_box_blur must be off, on, loaded or even", O2N_GAME_INFO_NAME, gi->box_blur_bad_line);
    }
    if (gi->zcull_keep_bad_line) {
        FAIL("%s line %u: gpu_zcull_keep must be off, on or loaded", O2N_GAME_INFO_NAME, gi->zcull_keep_bad_line);
    }
    if (gi->early_z_bad_line) {
        FAIL("%s line %u: gpu_early_z must be off, on or loaded", O2N_GAME_INFO_NAME, gi->early_z_bad_line);
    }
    if (gi->lod_bad_line) {
        FAIL("%s line %u: gpu_lod must be off, on or loaded", O2N_GAME_INFO_NAME, gi->lod_bad_line);
    }
    if (gi->inst_prefetch_bad_line) {
        FAIL("%s line %u: gpu_inst_prefetch must be off or on", O2N_GAME_INFO_NAME, gi->inst_prefetch_bad_line);
    }
    if (gi->addons_bad_line) {
        FAIL("%s line %u: addon must be a number from 1 to 65535 and a file's name of up to 61 letters, digits, _ - . (32 lines at most, no number twice)", O2N_GAME_INFO_NAME, gi->addons_bad_line);
    }
    if (gi->framegen_bad_line) {
        FAIL("%s line %u: gpu_framegen must be off, on or loaded, the last two with ahead after them or not", O2N_GAME_INFO_NAME, gi->framegen_bad_line);
    }
    if (gi->taau3_defade_bad_line) {
        FAIL("%s line %u: gpu_taau3_defade must be off, on, loaded, auto or exact", O2N_GAME_INFO_NAME,
             gi->taau3_defade_bad_line);
    }
    if (gi->sun_gate_bad_line) {
        FAIL("%s line %u: gpu_sun_gate must be off, count, on or sparse", O2N_GAME_INFO_NAME, gi->sun_gate_bad_line);
    }
    if (gi->sun_gate_steps_bad_line) {
        FAIL("%s line %u: gpu_sun_gate_steps must be 1 to %u steps, each a threshold above 0 and up to 1, optionally "
             "/1 to /4 cascades", O2N_GAME_INFO_NAME, gi->sun_gate_steps_bad_line, (unsigned)O2N_SUN_GATE_STEPS);
    }
    if (gi->sun_gate_px_bad_line) {
        FAIL("%s line %u: gpu_sun_gate_px must be 0 to 65536 pixels", O2N_GAME_INFO_NAME, gi->sun_gate_px_bad_line);
    }
    if (gi->cond_skip_bad_line) {
        FAIL("%s line %u: gpu_cond_skip must be off, on, alternate, count, on prepass, on prepass alternate or on prepass count", O2N_GAME_INFO_NAME, gi->cond_skip_bad_line);
    }
    if (gi->cut_outlines_bad_line) {
        FAIL("%s line %u: gpu_cut_outlines must be off, on, alternate, velocity, velocity_alternate, or small or "
             "small_alternate with an optional percentage (5 to 100)",
             O2N_GAME_INFO_NAME, gi->cut_outlines_bad_line);
    }
    if (gi->shadow_copy_bad_line) {
        FAIL("%s line %u: gpu_shadow_copy must be off, on or check", O2N_GAME_INFO_NAME, gi->shadow_copy_bad_line);
    }
    if (gi->shadow_census_bad_line) {
        FAIL("%s line %u: gpu_shadow_census must be off or on", O2N_GAME_INFO_NAME, gi->shadow_census_bad_line);
    }
    if (gi->lut_keep_bad_line) {
        FAIL("%s line %u: gpu_lut_keep must be off, count, on or cycle", O2N_GAME_INFO_NAME, gi->lut_keep_bad_line);
    }
    if (gi->cvar_alt_bad_line) {
        FAIL("%s line %u: cvar_alt must be '<module>+0x<offset> f32|i32 <a> <b>' with a and b different (at most %u "
             "lines)",
             O2N_GAME_INFO_NAME, gi->cvar_alt_bad_line, O2N_CVAR_ALT_MAX);
    }
    if (gi->taau3_lock_bad_line) {
        FAIL("%s line %u: gpu_taau3_lock must be off, on, edge or slim", O2N_GAME_INFO_NAME,
             gi->taau3_lock_bad_line);
    }
    if (gi->taau3_sharp_bad_line) {
        FAIL("%s line %u: gpu_taau3_sharp must be off or on", O2N_GAME_INFO_NAME, gi->taau3_sharp_bad_line);
    }
    if (gi->taau3_alias_bad_line) {
        FAIL("%s line %u: gpu_taau3_alias must be off or on", O2N_GAME_INFO_NAME, gi->taau3_alias_bad_line);
    }
    if (gi->taau3_bad_line) {
        FAIL("%s line %u: gpu_taau3 must be off, on or alternate", O2N_GAME_INFO_NAME, gi->taau3_bad_line);
    }
    if (gi->taau_bad_line) {
        FAIL("%s line %u: gpu_taau must be off, on, alternate or measure", O2N_GAME_INFO_NAME, gi->taau_bad_line);
    }
    if (gi->alpha_scissor_bad_line) {
        FAIL("%s line %u: gpu_alpha_scissor must be off, on or alternate", O2N_GAME_INFO_NAME,
             gi->alpha_scissor_bad_line);
    }
    if (gi->point_fold_bad_line) {
        FAIL("%s line %u: gpu_point_fold must be off, on or alternate", O2N_GAME_INFO_NAME,
             gi->point_fold_bad_line);
    }
    if (gi->fps_adaptive_alt_bad_line) {
        FAIL("%s line %u: fps_adaptive_alt must be on or off", O2N_GAME_INFO_NAME,
             gi->fps_adaptive_alt_bad_line);
    }
    if (gi->fps_adaptive_up_bad_line) {
        FAIL("%s line %u: fps_adaptive_up must be 0 or a percent from 50 to 100, then optionally 16 to 256 frames",
             O2N_GAME_INFO_NAME,
             gi->fps_adaptive_up_bad_line);
    }
    if (gi->fps_adaptive_bad_line) {
        FAIL("%s line %u: fps_adaptive must be 0 or a rate from 10 to 60", O2N_GAME_INFO_NAME,
             gi->fps_adaptive_bad_line);
    }
    if (gi->quad_clear_bad_line) {
        FAIL("%s line %u: gpu_quad_clear must be off, on or alternate", O2N_GAME_INFO_NAME,
             gi->quad_clear_bad_line);
    }
    if (gi->service_core3_priority_bad_line) {
        FAIL("%s line %u: service_core3_priority must be 24 to 59", O2N_GAME_INFO_NAME,
             gi->service_core3_priority_bad_line);
    }
    if (gi->service_core3_bad_line) {
        FAIL("%s line %u: service_core3 must be on, off or alternate", O2N_GAME_INFO_NAME,
             gi->service_core3_bad_line);
    }
    if (gi->compute_inval_bad_line) {
        FAIL("%s line %u: gpu_compute_inval must be on, off or alternate", O2N_GAME_INFO_NAME,
             gi->compute_inval_bad_line);
    }
    if (gi->bind_cache_bad_line) {
        FAIL("%s line %u: gpu_bind_cache must be off, on or alternate", O2N_GAME_INFO_NAME,
             gi->bind_cache_bad_line);
    }
    if (gi->gs_fold_bad_line) {
        FAIL("%s line %u: gpu_gs_fold must be off, on or alternate", O2N_GAME_INFO_NAME,
             gi->gs_fold_bad_line);
    }
    if (gi->lock_spin_bad_line) {
        FAIL("%s line %u: lock_spin must be off, on or alternate", O2N_GAME_INFO_NAME,
             gi->lock_spin_bad_line);
    }
    if (gi->nvn_command_ask_bad_line) {
        FAIL("%s line %u: nvn_command_ask must be driver, remember, spill or alternate",
             O2N_GAME_INFO_NAME,
             gi->nvn_command_ask_bad_line);
    }
    if (gi->swapchain_images_bad_line) {
        FAIL("%s line %u: gpu_swapchain_images must be game or 2 to 6", O2N_GAME_INFO_NAME,
             gi->swapchain_images_bad_line);
    }
    if (gi->present_pacing_bad_line) {
        FAIL("%s line %u: present_pacing must be off or on", O2N_GAME_INFO_NAME,
             gi->present_pacing_bad_line);
    }
    if (gi->nvn_command_min_bad_line) {
        FAIL("%s line %u: nvn_command_min must be 512, 1024, 2048, 4096, 8192 or 16384",
             O2N_GAME_INFO_NAME, gi->nvn_command_min_bad_line);
    }
    if (gi->clear_skip_bad_line) {
        FAIL("%s line %u: gpu_clear_skip must be on, off or alternate", O2N_GAME_INFO_NAME,
             gi->clear_skip_bad_line);
    }
    if (gi->async_submit_bad_line) {
        FAIL("%s line %u: gpu_async_submit must be on or off", O2N_GAME_INFO_NAME,
             gi->async_submit_bad_line);
    }
    if (gi->sync_ahead_bad_line) {
        FAIL("%s line %u: gpu_sync_ahead must be off, on or alternate", O2N_GAME_INFO_NAME,
             gi->sync_ahead_bad_line);
    }
    if (gi->render_cond_bad_line) {
        FAIL("%s line %u: gpu_render_condition must be on, off or alternate",
             O2N_GAME_INFO_NAME, gi->render_cond_bad_line);
    }
    if (gi->tiled_cache_bad_line) {
        FAIL("%s line %u: gpu_tiled_cache must be off, on or alternate", O2N_GAME_INFO_NAME,
             gi->tiled_cache_bad_line);
    }
    if (gi->mark_targets_bad_line) {
        FAIL("%s line %u: gpu_mark_targets must be off, on or noblend", O2N_GAME_INFO_NAME,
             gi->mark_targets_bad_line);
    }
    if (gi->zcull_bad_line) {
        FAIL("%s line %u: gpu_zcull must be on or off", O2N_GAME_INFO_NAME,
             gi->zcull_bad_line);
    }
    if (gi->compression_bad_line) {
        FAIL("%s line %u: gpu_compression must be off or on", O2N_GAME_INFO_NAME,
             gi->compression_bad_line);
    }
    if (gi->clock_line_bad_line) {
        FAIL("%s line %u: clock_line must be off or on", O2N_GAME_INFO_NAME,
             gi->clock_line_bad_line);
    }
    if (gi->cached_pools_bad_line) {
        FAIL("%s line %u: gpu_cached_pools must be uncached or cached", O2N_GAME_INFO_NAME,
             gi->cached_pools_bad_line);
    }
    if (gi->shader_swap_bad_line) {
        FAIL("%s line %u: shader_swap must be '[@<option>] <key> <key> [note]' (an option "
             "declared above, two different keys of 16 hex digits, at most %u lines)",
             O2N_GAME_INFO_NAME, gi->shader_swap_bad_line, O2N_SHADER_SWAP_MAX);
    }
    if (gi->shader_depth_off_bad_line) {
        FAIL("%s line %u: shader_depth_off must be '[@<option>] <key> [note]' (an option "
             "declared above, a key of 16 hex digits no line above names, at most %u lines)",
             O2N_GAME_INFO_NAME, gi->shader_depth_off_bad_line, O2N_SHADER_DEPTH_OFF_MAX);
    }
    if (gi->timestamps_bad_line) {
        FAIL("%s line %u: gpu_timestamps must be ns or raw", O2N_GAME_INFO_NAME,
             gi->timestamps_bad_line);
    }
    if (gi->dither_bad_line) {
        FAIL("%s line %u: gpu_ordered_dither must be keep or flat", O2N_GAME_INFO_NAME,
             gi->dither_bad_line);
    }
    if (gi->bisect_bad_line) {
        FAIL("%s line %u: gpu_bisect takes 16-digit shader keys (256 in all), gpu_bisect_ms a "
             "phase length of 100-60000 ms", O2N_GAME_INFO_NAME, gi->bisect_bad_line);
    }
    if (gi->refresh_test_bad_line) {
        FAIL("%s line %u: display_rate_test must be <Hz 45..60> <start s 0..3600> <length s 5..600>, or live",
             O2N_GAME_INFO_NAME, gi->refresh_test_bad_line);
    }
    if (gi->cpu_profile_bad_line) {
        FAIL("%s line %u: cpu_profile must be '<start s> <length s> <hz>' with 0 <= start <= 3600, "
             "1 <= length <= 600, 10 <= hz <= 1000",
             O2N_GAME_INFO_NAME, gi->cpu_profile_bad_line);
    }
    if (gi->stall_samples_bad_line) {
        FAIL("%s line %u: stall_samples must be two whole seconds, 5 <= first < second <= "
             "3600",
             O2N_GAME_INFO_NAME, gi->stall_samples_bad_line);
    }
    if (gi->stall_dump_bad_line) {
        FAIL("%s line %u: stall_dump must be '<module>+0x<offset> x<19..28><steps>:0x<size>' "
             "(include/o2n/peek.h), at most %u lines",
             O2N_GAME_INFO_NAME, gi->stall_dump_bad_line, O2N_PEEK_MAX);
    }
    snprintf(path, sizeof(path), "%s/%s", O2N_GAMES_DIR, game);
    o2n_nvn_set_write_dir(path);
    if (o2n_title_note()[0]) {
        O2N_HEAD("%s", o2n_title_note());
    }
    if (o2n_title()) {
        snprintf(path, sizeof(path), O2N_TITLE_PORT);
    }
    o2n_nvn_set_game_dir(path); /* the shader pack is read from here */
    if (o2n_dump_discover(path, &g_b.dump, err, errsz) != 0) {
        O2N_ERR("boot failed: %s", err);
        goto fail;
    }
    O2N_HEAD("exefs %s (version %u), romfs %s", g_b.dump.exefs, g_b.dump.exefs_version,
             g_b.dump.romfs[0] ? g_b.dump.romfs : "(none)");
    {
        size_t len;
        snprintf(path, sizeof(path), "%s/main.npdm", g_b.dump.exefs);
        uint8_t *data = read_file(path, &len, 0);
        if (!data) {
            FAIL("cannot read %s", path);
        }
        char perr[128];
        int prc = o2n_npdm_parse(data, len, &g_b.npdm, perr, sizeof(perr));
        free(data);
        if (prc != 0) {
            FAIL("main.npdm: %s", perr);
        }
    }
    const O2nNpdm *np = &g_b.npdm;
    O2N_INFO("npdm \"%s\" program %016lx: %s, %s-bit, address space %u, main thread prio %u core "
             "%u stack 0x%x, threads prio %u..%u cores %u..%u, system resource 0x%x",
             np->name, (unsigned long)np->program_id, np->switch2 ? "Switch 2" : "Switch 1",
             np->is_64bit ? "64" : "32", np->address_space, np->main_priority, np->main_core,
             np->main_stack_size, np->highest_priority, np->lowest_priority, np->min_core,
             np->max_core, np->system_resource);
    if (!np->is_64bit) {
        FAIL("32-bit programs are not supported");
    }

    /* 3. Module headers and layout. */
    for (uint32_t k = 0; k < g_b.dump.module_count; k++) {
        size_t len;
        snprintf(path, sizeof(path), "%s/%s", g_b.dump.exefs, g_b.dump.modules[k]);
        uint8_t *hdr = read_file(path, &len, O2N_NSO_HEADER_SIZE);
        if (!hdr) {
            FAIL("cannot read %s", path);
        }
        O2nNsoHeader h;
        char perr[128];
        int prc = o2n_nso_parse(hdr, O2N_NSO_HEADER_SIZE, len, &h, perr, sizeof(perr));
        free(hdr);
        if (prc != 0) {
            FAIL("%s: %s", g_b.dump.modules[k], perr);
        }
        o2n_layout_add(&g_b.lay, g_b.dump.modules[k], &h);
    }
    const O2nModuleLayout *last = &g_b.lay.mod[g_b.lay.count - 1];
    uint64_t modules_end = last->offset + last->size;
    log_memory("before load");
    o2n_logfile_pump();

    /* 4. Load into the arena source. */
    g_b.extra = O2N_ALIGN_UP(modules_end, O2N_HEAP_ALIGN);
    rc = o2n_heap_set_extra(g_b.extra, &g_b.src);
    if (R_FAILED(rc)) {
        FAIL("heap for 0x%lx bytes of modules: 0x%x", (unsigned long)g_b.extra, rc);
    }
    g_b.heap = true;
    memset((void *)(uintptr_t)g_b.src, 0, modules_end);
    g_b.opt.scale_ticks = np->switch2;
    g_b.opt.gate_entry = (uint64_t)(uintptr_t)&o2n_svc_trampoline;
    uint64_t patch_words = 0;
    for (uint32_t m = 0; m < g_b.lay.count; m++) {
        O2nModuleLayout *ml = &g_b.lay.mod[m];
        size_t len;
        u64 t0 = armGetSystemTick();
        snprintf(path, sizeof(path), "%s/%s", g_b.dump.exefs, ml->name);
        uint8_t *file = read_file(path, &len, 0);
        if (!file) {
            FAIL("cannot read %s", path);
        }
        char perr[128];
        int lrc = o2n_nso_load(&ml->hdr, file, len, (uint8_t *)(uintptr_t)(g_b.src + ml->offset),
                               ml->size, perr, sizeof(perr));
        free(file);
        if (lrc != 0) {
            FAIL("%s: %s", ml->name, perr);
        }
        char bid[33];
        o2n_build_id_hex(ml->hdr.module_id, bid);
        O2nPrefix *pf = &g_prefix[m];
        char pferr[160];
        if (o2n_prefix_read(g_b.dump.exefs, ml->name, pf, pferr, sizeof(pferr)) != 0) {
            FAIL("%s", pferr);
        }
        O2nRewriteStats st;
        o2n_rewrite_scan((const uint32_t *)(uintptr_t)(g_b.src + ml->offset),
                         ml->hdr.seg[0].size / 4, &g_b.opt, &st);
        if (pf->present) {
            /* Rewritten offline: nothing may be left for the boot-time rewriter
               but the SVC and counter reads inside its own stubs. */
            if (strncmp(pf->build_id, bid, 32) != 0) {
                FAIL("%s: a57fix manifest is for build %s, the module is %s", ml->name,
                     pf->build_id, bid);
            }
            if (st.unsupported || st.sites[O2N_SITE_RET_PAC] || st.sites[O2N_SITE_NOP] ||
                st.sites[O2N_SITE_RCPC] || st.sites[O2N_SITE_LSE]) {
                FAIL("%s: a57fix module still has ret_pac %u nop %u rcpc %u lse %u unsupported %u",
                     ml->name, st.sites[O2N_SITE_RET_PAC], st.sites[O2N_SITE_NOP],
                     st.sites[O2N_SITE_RCPC], st.sites[O2N_SITE_LSE], st.unsupported);
            }
            if (pf->svc_gate && pf->gate_slot + 8 > ml->size) {
                FAIL("%s: a57fix gate slot 0x%lx is outside the module (0x%lx bytes)", ml->name,
                     (unsigned long)pf->gate_slot, (unsigned long)ml->size);
            }
            if (!pf->svc_gate && st.sites[O2N_SITE_SVC]) {
                O2N_ERR("%s: a57fix kept %u SVC(s) ungated: the gate does not see them", ml->name,
                        st.sites[O2N_SITE_SVC]);
            }
            O2N_INFO("%-8s build %s at +0x%08lx size 0x%08lx: rewritten offline by a57fix (from "
                     "%s, delta 0x%lx, svc %s, ticks %s)",
                     ml->name, bid, (unsigned long)ml->offset, (unsigned long)ml->size,
                     pf->original_build_id, (unsigned long)pf->delta,
                     pf->svc_gate ? "gated" : "kept", pf->ticks_scaled ? "scaled" : "kept");
            o2n_logfile_pump();
            continue;
        }
        O2N_INFO("%-8s build %s at +0x%08lx size 0x%08lx: ret_pac %u nop %u rcpc %u lse %u svc "
                 "%u tick %u (read+load+scan %lu ms)",
                 ml->name, bid, (unsigned long)ml->offset, (unsigned long)ml->size,
                 st.sites[O2N_SITE_RET_PAC], st.sites[O2N_SITE_NOP], st.sites[O2N_SITE_RCPC],
                 st.sites[O2N_SITE_LSE], st.sites[O2N_SITE_SVC], st.sites[O2N_SITE_TICK],
                 (unsigned long)(armTicksToNs(armGetSystemTick() - t0) / 1000000));
        if (st.unsupported) {
            FAIL("%s: %u instruction(s) the rewriter cannot translate; first %08x at text+0x%x",
                 ml->name, st.unsupported, st.first_unsupported_insn, st.first_unsupported_off);
        }
        patch_words += st.patch_words;
        o2n_logfile_pump();
    }
    patch_words += o2n_hook_reserve_words(g_o2n_gfx_hook_count);
    patch_words += o2n_hook_reserve_words(6u); /* (sf364) addon */
    patch_words += 2u * o2n_hook_reserve_words(1); /* (7.32) films */
    patch_words += o2n_hook_reserve_words(g_o2n_movie_hook_count);
    patch_words += o2n_hook_reserve_words(g_o2n_vdec_hook_count);
    patch_words += o2n_hook_reserve_words(O2N_GAME_LOG_MAX);
    patch_words += o2n_probe_reserve_words(O2N_PROBE_SLOTS);
    patch_words += o2n_hook_reserve_words(1); /* memset (o2n/zerofill.h) */
    patch_words += 2u * o2n_hook_reserve_words(O2N_PM_PADS); /* P3R fork (sf108): the pad reads, wrapped, with trampolines */
    patch_words += 4u * o2n_hook_reserve_words(1);           /* (sf164) gpu_sun_cache's wrap, (sf167) gpu_sun_cull's */
    patch_words += 2u * o2n_hook_reserve_words(1);           /* (sf181) page_cache's wrap */
    patch_words += 2u * o2n_hook_reserve_words(1);           /* (sf194) pacing's */
    patch_words += 2u * o2n_hook_reserve_words(1);           /* (sf205) pacing_ui's */
    patch_words += 6u * o2n_hook_reserve_words(1);           /* (sf223, sf349t) previous_pose's two and its third */
    patch_words += 4u * o2n_hook_reserve_words(1);           /* (sf245) collect_calm's two */
    patch_words += 2u * o2n_hook_reserve_words(1);           /* (sf252) nav_behind's */
    patch_words += 6u * o2n_hook_reserve_words(1);           /* (sf261, sf262, sf273) camera_step's three */
    patch_words += 4u * o2n_hook_reserve_words(1);           /* (sf271) keep_targets', (sf440) targets_floor's */
    patch_words += 2u * (1u + O2N_CH_ALSO) * o2n_hook_reserve_words(1); /* (7.32) cheats' */
    patch_words += 2u * O2N_OWN_N * o2n_hook_reserve_words(1); /* (7.32) own.c's */
    patch_words += 6u * o2n_hook_reserve_words(1);           /* (7.32) objects' three */
    patch_words += 8u * (o2n_hook_reserve_words(1) + O2N_WRAP_FAR_WORDS); /* (7.32) the sounds' of mods */
    patch_words += 4u * o2n_hook_reserve_words(1);           /* (sf544) fast_unlock's, fast_unpack's */
    patch_words += 2u * o2n_hook_reserve_words(1);           /* (7.32) shader_stubs' */
    patch_words += o2n_anim_reserve_words();                 /* (sf182) anim_fast */
    patch_words += o2n_bind_reserve_words();                 /* (sf184) bind_fast */
    patch_words += o2n_work_reserve_words();                 /* (sf328) anim_work */
    patch_words += o2n_gf_reserve_words();                   /* (sf328) game_fast */
    patch_words += o2n_rr_reserve_words();                   /* (sf361) res_rule */
    patch_words += o2n_rtc_reserve_words();                  /* (sf331) rt_chain */
    patch_words += o2n_mh_reserve_words();                   /* (sf528) menu_hold */
    /* The profile's code cave (o2n/patch.h), for every patch of module
       "cave" whether its option is on or not, and 16-byte alignment. */
    const uint32_t cave_bytes = o2n_cave_need(&gi->code, gi->patch, gi->patch_count);
    if (cave_bytes > O2N_PATCH_CAVE_MAX) {
        FAIL("%s: the patches and code lines of module cave need 0x%x bytes; at most 0x%x",
             O2N_GAME_INFO_NAME, cave_bytes, O2N_PATCH_CAVE_MAX);
    }
    patch_words += cave_bytes ? cave_bytes / 4 + 4 : 0;
    o2n_layout_finish(&g_b.lay, patch_words);
    g_b.stack_size = O2N_ALIGN_UP(np->main_stack_size ? np->main_stack_size : 0x100000, 0x1000);
    g_b.stack_src = g_b.src + g_b.lay.total_size;
    uint64_t need = O2N_ALIGN_UP(g_b.lay.total_size + g_b.stack_size, O2N_HEAP_ALIGN);
    if (need > g_b.extra) {
        rc = o2n_heap_set_extra(need, NULL);
        if (R_FAILED(rc)) {
            FAIL("heap for patch area and stack (0x%lx bytes): 0x%x", (unsigned long)need, rc);
        }
        g_b.extra = need;
    }
    memset((void *)(uintptr_t)(g_b.src + modules_end), 0, need - modules_end);
    /* Video recording: its buffer is set aside here, at the end of the
       runtime's part of the heap, so the game's heap starts after it. The
       graphics service hands it to am on the game's own am session, after
       game entry (gfx_service.c record_start), when no cleanup() can shrink
       the heap over it any more. */
    char pm_dir[O2N_PATH_MAX];
    snprintf(pm_dir, sizeof(pm_dir), "%s/%s", O2N_GAMES_DIR, game);
    if (cfg->video_capture || (gi->port_menu && o2n_pm_saved(pm_dir, "video", 0) == 1u)) { /* (7.32) the menu's row Video recording */
        uint64_t with = g_b.extra + O2N_VIDEO_CAPTURE_BYTES;
        rc = o2n_heap_set_extra(with, NULL);
        if (R_FAILED(rc)) {
            O2N_ERR("video_capture: no 0x%lx bytes for the recording buffer (0x%x); recording is "
                    "off",
                    (unsigned long)O2N_VIDEO_CAPTURE_BYTES, rc);
        } else {
            g_b.record = g_b.src + g_b.extra;
            g_b.extra = with;
            O2N_INFO("video_capture: 0x%lx bytes set aside for the recording buffer",
                     (unsigned long)O2N_VIDEO_CAPTURE_BYTES);
        }
    }
    O2N_INFO("arena 0x%lx bytes (patch area 0x%lx at +0x%lx), stack 0x%lx", (unsigned long)
             g_b.lay.total_size, (unsigned long)g_b.lay.patch_size,
             (unsigned long)g_b.lay.patch_offset, (unsigned long)g_b.stack_size);

    /* 5. Rewrite and map. */
    uint32_t self_rc;
    Handle self = o2n_loader_self(&self_rc);
    if (!self) {
        FAIL("own process handle: 0x%x", self_rc);
    }
    int movie_hooks = 0;
    int vdec_hooks = 0;
    {
        char rerr[160] = "";
        u64 t0 = armGetSystemTick();
        virtmemLock();
        g_b.dst = find_code(g_b.lay.total_size, g_b.src, gi->code_small);
        int wrc = g_b.dst ? 0 : -1;
        O2nRewriteTarget t = {
            .patch = (uint32_t *)(uintptr_t)(g_b.src + g_b.lay.patch_offset),
            .patch_cap = g_b.lay.patch_size / 4,
            .patch_addr = g_b.dst + g_b.lay.patch_offset,
        };
        for (uint32_t m = 0; m < g_b.lay.count && wrc == 0; m++) {
            const O2nModuleLayout *ml = &g_b.lay.mod[m];
            if (g_prefix[m].present) {
                if (g_prefix[m].svc_gate) {
                    *(volatile uint64_t *)(uintptr_t)(g_b.src + ml->offset + g_prefix[m].gate_slot) =
                        (uint64_t)(uintptr_t)&o2n_svc_trampoline;
                }
                continue;
            }
            t.text = (uint32_t *)(uintptr_t)(g_b.src + ml->offset);
            t.text_words = ml->hdr.seg[0].size / 4;
            t.text_addr = g_b.dst + ml->offset;
            O2nRewriteStats st;
            wrc = o2n_rewrite_apply(&t, &g_b.opt, &st, rerr, sizeof(rerr));
            if (wrc != 0) {
                char tmp[160];
                snprintf(tmp, sizeof(tmp), "%s: %s", ml->name, rerr);
                strcpy(rerr, tmp);
            }
        }
        /* The SDK functions the nn::nifm profile hook calls (s2only.c). */
        if (wrc == 0) {
            O2nS2Nifm nifm = {find_sym(O2N_S2_NIFM_GENERAL_SERVICE, false),
                              find_sym(O2N_S2_NIFM_CONVERT_V1, false)};
            o2n_s2_nifm_set_sdk(&nifm);
        }
        /* Graphics hooks: after the rewrite, so they replace whatever it put
           at a function's first instruction. The graphics table's stops for
           nn::codec step aside when the runtime's decoder takes it over. */
        bool hooked[64] = {false};
        bool vdec_on = wrc == 0 && vdec_complete(false);
        for (uint32_t i = 0; i < g_o2n_gfx_hook_count && vdec_on; i++) {
            for (uint32_t j = 0; j < g_o2n_vdec_hook_count && !hooked[i]; j++) {
                hooked[i] = strcmp(g_o2n_gfx_hooks[i].name, g_o2n_vdec_hooks[j].name) == 0;
            }
        }
        for (uint32_t m = 0; m < g_b.lay.count && wrc == 0; m++) {
            const O2nModuleLayout *ml = &g_b.lay.mod[m];
            int n = o2n_hook_install((uint8_t *)(uintptr_t)(g_b.src + ml->offset), ml->size,
                                     &ml->hdr, g_b.dst + ml->offset, &t, g_o2n_gfx_hooks,
                                     g_o2n_gfx_hook_count, hooked, rerr, sizeof(rerr));
            if (n < 0) {
                char tmp[160];
                snprintf(tmp, sizeof(tmp), "%s: %s", ml->name, rerr);
                strcpy(rerr, tmp);
                wrc = -1;
            } else if (n > 0) {
                O2N_INFO("%-8s %d graphics hook(s) installed", ml->name, n);
            }
        }
        for (uint32_t i = 0; i < g_o2n_gfx_hook_count && wrc == 0; i++) {
            if (!hooked[i]) {
                O2N_INFO("graphics hook %s: no module defines it", g_o2n_gfx_hooks[i].name);
            }
        }
        if (gi->addons_n && wrc == 0) { /* (sf364) o2n/addons.h */
            static const O2nHookDef k_aoc[6] = {{"_ZN2nn3aoc17CountAddOnContentEv", (uint64_t)(uintptr_t)&o2n_addons_count},
                                                {"_ZN2nn3aoc16ListAddOnContentEPiii", (uint64_t)(uintptr_t)&o2n_addons_list},
                                                {"_ZN2nn3aoc19PrepareAddOnContentEi", (uint64_t)(uintptr_t)&o2n_addons_prepare},
                                                {"_ZN2nn3aoc21GetAddOnContentBaseIdEv", (uint64_t)(uintptr_t)&o2n_addons_base},
                                                {"_ZN2nn3aoc23NotifyMountAddOnContentENS_3ncm6DataIdE", (uint64_t)(uintptr_t)&o2n_addons_notify},
                                                {"_ZN2nn3aoc25NotifyUnmountAddOnContentENS_3ncm6DataIdE", (uint64_t)(uintptr_t)&o2n_addons_notify}};
            /* All six or none: a list whose contents cannot be mounted ends the game. */
            uint32_t found = 0;
            for (uint32_t h = 0; h < 6u; h++) {
                for (uint32_t m = 0; m < g_b.lay.count; m++) {
                    const O2nModuleLayout *ml = &g_b.lay.mod[m];
                    if (o2n_hook_find((const uint8_t *)(uintptr_t)(g_b.src + ml->offset), ml->size, &ml->hdr, k_aoc[h].name)) {
                        found++;
                        break;
                    }
                }
            }
            char aerr[160] = "";
            if (found != 6u) {
                O2N_ERR("addon: %u of the 6 nn::aoc functions are in this game's modules; the system is asked, as without the setting", found);
            } else if (!o2n_addons_set(gi->addons, gi->addons_n, aerr, sizeof(aerr))) {
                O2N_ERR("addon: %s; the system is asked, as without the setting", aerr);
            } else {
                bool there[6] = {false};
                for (uint32_t m = 0; m < g_b.lay.count && wrc == 0; m++) {
                    const O2nModuleLayout *ml = &g_b.lay.mod[m];
                    if (o2n_hook_install((uint8_t *)(uintptr_t)(g_b.src + ml->offset), ml->size, &ml->hdr, g_b.dst + ml->offset, &t, k_aoc, 6, there, rerr, sizeof(rerr)) < 0) {
                        wrc = -1;
                    }
                }
                O2N_INFO("addon: the game is told it has %u add-on contents", gi->addons_n);
            }
        }
        /* The SDK's memset, for zero fills of lazy memory (o2n/zerofill.h):
           the sdk module's, else the first module's that defines it, when its
           first instruction is the cbz the hook takes over. */
        for (int pass = 0; pass < 2 && wrc == 0 && !g_o2n_zero_fill.body; pass++) {
            for (uint32_t m = 0; m < g_b.lay.count && !g_o2n_zero_fill.body; m++) {
                const O2nModuleLayout *ml = &g_b.lay.mod[m];
                if (pass == 0 && strcmp(ml->name, "sdk") != 0) {
                    continue;
                }
                uint8_t *img = (uint8_t *)(uintptr_t)(g_b.src + ml->offset);
                uint64_t off = o2n_hook_find(img, ml->size, &ml->hdr, "memset");
                if (!off) {
                    continue;
                }
                uint32_t first = o2n_rd32(img + off);
                if (!o2n_zero_fill_entry_ok(first)) {
                    O2N_INFO("%-8s memset begins with 0x%08x, not cbz x2: zero fills are not "
                             "hooked",
                             ml->name, first);
                    pass = 2;
                    break;
                }
                char why[96];
                if (!o2n_hook_install_at(img, ml->hdr.seg[0].size, g_b.dst + ml->offset, &t, off,
                                         0, (uint64_t)(uintptr_t)o2n_memset_entry, why,
                                         sizeof(why))) {
                    o2n_snprintf(rerr, sizeof(rerr), "%s memset: %s", ml->name, why);
                    wrc = -1;
                    break;
                }
                g_o2n_zero_fill.body = g_b.dst + ml->offset + off + 4;
                O2N_INFO("%-8s memset hooked for zero fills of lazy memory", ml->name);
            }
        }
        /* P3R fork (sf108), port_menu: the SDK's pad reads go through port_menu.c, which sees + and - and keeps the menu's
           presses from the game. */
        for (uint32_t i = 0; i < O2N_PM_PADS && wrc == 0 && gi->port_menu; i++) {
            uint64_t target = 0, orig = 0;
            const char *name = o2n_pm_pad(i, &target);
            for (uint32_t m = 0; m < g_b.lay.count && !orig; m++) {
                const O2nModuleLayout *ml = &g_b.lay.mod[m];
                uint8_t *img = (uint8_t *)(uintptr_t)(g_b.src + ml->offset);
                const uint64_t off = o2n_hook_find(img, ml->size, &ml->hdr, name);
                char why[96];
                if (!off) {
                    continue;
                }
                if (!o2n_hook_install_wrap_at(img, ml->hdr.seg[0].size, g_b.dst + ml->offset, &t, off, target, &orig, why,
                                              sizeof(why))) {
                    O2N_ERR("%-8s port menu: %s: %s; the menu stays off", ml->name, name, why);
                    break;
                }
                o2n_pm_set_pad(i, orig);
            }
            if (!orig) {
                O2N_INFO("port menu: no module defines %s", name);
            }
        }
        /* P3R fork (sf183), hook_spare: free words in a module's own text, for the hooks below that the patch area is too far from. */
        for (uint32_t m = 0; m < g_b.lay.count && wrc == 0 && gi->hook_spare_words; m++) {
            const O2nModuleLayout *ml = &g_b.lay.mod[m];
            const uint64_t at = gi->hook_spare_at.offset, words = gi->hook_spare_words;
            if (strcmp(ml->name, gi->hook_spare_at.module) != 0) {
                continue;
            }
            uint32_t *w = (uint32_t *)(uintptr_t)(g_b.src + ml->offset + at);
            uint64_t n = 0;
            while (at + 4u * words <= ml->hdr.seg[0].size && n < words && !w[n]) {
                n++;
            }
            if (n < words) {
                O2N_ERR("%-8s hook_spare +0x%lx: word %lu of %lu is in use; hooks far from the patch area stay out", ml->name,
                        (unsigned long)at, (unsigned long)n, (unsigned long)words);
                continue;
            }
            t.spare = w;
            t.spare_cap = words;
            t.spare_addr = g_b.dst + ml->offset + at;
            t.line_img = (uint8_t *)(uintptr_t)(g_b.src + ml->offset); /* (sf332) the stubs lie in front of them */
            t.line_next = 0x1000u;
            t.line_end = at & ~0xFFFull;
        }
        /* P3R fork (sf164), gpu_sun_cache: the engine's setup of a shadow's draw commands goes through suncache.c. Another word at
           the place is another build of the game: the feature stays off. */
        for (uint32_t m = 0; m < g_b.lay.count && wrc == 0 && gi->sun_cache; m++) {
            const O2nModuleLayout *ml = &g_b.lay.mod[m];
            const O2nPatch *g = &gi->sun_cache_at;
            if (strcmp(ml->name, g->module) != 0) {
                continue;
            }
            uint8_t *img = (uint8_t *)(uintptr_t)(g_b.src + ml->offset);
            char why[96] = "not in its text";
            uint64_t orig = 0;
            if (g->offset + 4u < ml->hdr.seg[0].size) {
                const uint32_t have = o2n_rd32(img + g->offset);
                if (have != g->old_word) {
                    o2n_snprintf(why, sizeof(why), "the word there is 0x%08x, not 0x%08x", have, g->old_word);
                } else if (!o2n_hook_install_wrap_at(img, ml->hdr.seg[0].size, g_b.dst + ml->offset, &t, g->offset,
                                                     o2n_suncache_target(), &orig, why, sizeof(why))) {
                    orig = 0;
                }
            }
            o2n_suncache_set(gi->sun_cache, orig);
            o2n_nvn_set_sun_cache(orig ? gi->sun_cache : 0u);
            if (orig) {
                static const char *const k_mode[] = {"off", "probe", "kept, off until a test turns it on", "kept"};
                O2N_INFO("%-8s the sun's casters: %s, the engine's list at +0x%x (gpu_sun_cache)", ml->name,
                         k_mode[gi->sun_cache & 3u], g->offset);
            } else {
                O2N_ERR("%-8s gpu_sun_cache +0x%x: %s; the feature stays off", ml->name, g->offset, why);
            }
            /* (sf167) gpu_sun_cull: the function that calls it, and the table that tells the skinned casters */
            const O2nPatch *c = &gi->sun_cull_at;
            if (orig && gi->sun_cache >= 2u && gi->sun_cull && strcmp(ml->name, c->module) == 0) {
                uint64_t caller = 0;
                o2n_snprintf(why, sizeof(why), "not in its text");
                if (c->offset + 4u < ml->hdr.seg[0].size) {
                    const uint32_t have = o2n_rd32(img + c->offset);
                    if (have != c->old_word) {
                        o2n_snprintf(why, sizeof(why), "the word there is 0x%08x, not 0x%08x", have, c->old_word);
                    } else if (!o2n_hook_install_wrap_at(img, ml->hdr.seg[0].size, g_b.dst + ml->offset, &t, c->offset,
                                                         o2n_suncull_target(), &caller, why, sizeof(why))) {
                        caller = 0;
                    }
                }
                o2n_suncull_set(caller ? gi->sun_cull : 0u, caller, g_b.dst + ml->offset + gi->sun_cull_table);
                if (caller) {
                    O2N_INFO("%-8s moving casters hidden from the sun: %s, asked at +0x%x, the skinned ones' table at +0x%lx "
                             "(gpu_sun_cull)", ml->name, gi->sun_cull == 2u ? "left out" : "drawn until a test turns it on", c->offset,
                             (unsigned long)gi->sun_cull_table);
                } else {
                    O2N_ERR("%-8s gpu_sun_cull +0x%x: %s; it stays off", ml->name, c->offset, why);
                }
            }
        }
        /* P3R fork (sf182), anim_fast: a word that is not there is another build of the game, whose own loops stay. */
        for (uint32_t m = 0; m < g_b.lay.count && wrc == 0 && gi->anim_fast; m++) {
            const O2nModuleLayout *ml = &g_b.lay.mod[m];
            if (strcmp(ml->name, "main") != 0) {
                continue;
            }
            char why[96];
            if (o2n_anim_install((uint8_t *)(uintptr_t)(g_b.src + ml->offset), ml->hdr.seg[0].size, g_b.dst + ml->offset, &t,
                                 gi->anim_fast == 2 ? O2N_ANIM_ALL : 0, why, sizeof(why))) {
                O2N_INFO("%-8s five animation loops of the game run as the runtime's own (anim_fast %s)", ml->name,
                         gi->anim_fast == 2 ? "on" : "loaded, off until poked");
                /* (sf328) anim_work: only behind it, it uses that file's constants. */
                if (gi->anim_work && o2n_work_install((uint8_t *)(uintptr_t)(g_b.src + ml->offset), ml->hdr.seg[0].size, g_b.dst + ml->offset, &t,
                                                      gi->anim_work == 2 ? O2N_WORK_ALL : 0, why, sizeof(why))) {
                    O2N_INFO("%-8s the workers' animation copies less and works nothing out twice (anim_work %s)", ml->name, gi->anim_work == 2 ? "on" : "loaded, off until poked");
                } else if (gi->anim_work) {
                    O2N_ERR("%-8s anim_work: %s; the game's own code stays", ml->name, why);
                }
            } else {
                O2N_ERR("%-8s anim_fast: %s; the game's own loops stay", ml->name, why);
            }
        }
        /* P3R fork (sf331), rt_chain: the same rule. */
        for (uint32_t m = 0; m < g_b.lay.count && wrc == 0 && gi->rt_chain; m++) {
            const O2nModuleLayout *ml = &g_b.lay.mod[m];
            if (strcmp(ml->name, "main") != 0) {
                continue;
            }
            char why[96];
            if (o2n_rtc_install((uint8_t *)(uintptr_t)(g_b.src + ml->offset), ml->hdr.seg[0].size, g_b.dst + ml->offset, &t,
                                gi->rt_chain == 2 ? 1u : 0u, why, sizeof(why))) { /* (sf335) not bit 2: the flush in front of the scene made the way 1.9 ms longer (exp447) */
                O2N_INFO("%-8s materials are evaluated with their last parameter (rt_chain %s)", ml->name, gi->rt_chain == 2 ? "on" : "loaded, off until poked");
            } else {
                O2N_ERR("%-8s rt_chain: %s; the engine's own order stays", ml->name, why);
            }
        }
        /* P3R fork (sf361), res_rule: the same rule. */
        for (uint32_t m = 0; m < g_b.lay.count && wrc == 0 && gi->res_rule; m++) {
            const O2nModuleLayout *ml = &g_b.lay.mod[m];
            if (strcmp(ml->name, "main") != 0) {
                continue;
            }
            char why[96];
            if (o2n_rr_install((uint8_t *)(uintptr_t)(g_b.src + ml->offset), ml->hdr.seg[0].size, g_b.dst + ml->offset, &t, gi->res_rule == 1u, why, sizeof(why))) {
                O2N_INFO("%-8s the size of the view goes by the port's own rule (res_rule %s)", ml->name, gi->res_rule == 1u ? "on" : "loaded, off until poked");
            } else {
                O2N_ERR("%-8s res_rule: %s; the engine's own rule stays", ml->name, why);
            }
        }
        /* P3R fork (sf528), menu_hold: the same rule. */
        for (uint32_t m = 0; m < g_b.lay.count && wrc == 0 && gi->menu_hold; m++) {
            const O2nModuleLayout *ml = &g_b.lay.mod[m];
            if (strcmp(ml->name, "main") != 0) {
                continue;
            }
            char why[96];
            if (!gi->rt_chain || !gi->unseen || !gi->pacing) {
                O2N_ERR("%-8s menu_hold: off, it needs rt_chain, gpu_unseen and pacing", ml->name);
            } else if (o2n_mh_install((uint8_t *)(uintptr_t)(g_b.src + ml->offset), ml->hdr.seg[0].size, g_b.dst + ml->offset, &t, gi->menu_hold == 1u ? O2N_MH_ALL : 0u, why, sizeof(why))) {
                O2N_INFO("%-8s the pause menu without the empty main view, at 60 frames where it holds them (menu_hold %s)", ml->name, gi->menu_hold == 1u ? "on" : "loaded, off until poked");
            } else {
                O2N_ERR("%-8s menu_hold: %s; the menu stays as it was", ml->name, why);
            }
        }
        /* P3R fork (sf328), game_fast: the same rule. */
        for (uint32_t m = 0; m < g_b.lay.count && wrc == 0 && gi->game_fast; m++) {
            const O2nModuleLayout *ml = &g_b.lay.mod[m];
            if (strcmp(ml->name, "main") != 0) {
                continue;
            }
            char why[96];
            if (o2n_gf_install((uint8_t *)(uintptr_t)(g_b.src + ml->offset), ml->hdr.seg[0].size, g_b.dst + ml->offset, &t,
                               gi->game_fast == 2 ? O2N_GF_ALL : 0, why, sizeof(why))) {
                O2N_INFO("%-8s the game thread's dearest functions run as the runtime's own (game_fast %s)", ml->name, gi->game_fast == 2 ? "on" : "loaded, off until poked");
            } else {
                O2N_ERR("%-8s game_fast: %s; the game's own functions stay", ml->name, why);
            }
        }
        /* P3R fork (sf184), bind_fast: the same rule. */
        for (uint32_t m = 0; m < g_b.lay.count && wrc == 0 && gi->bind_fast; m++) {
            const O2nModuleLayout *ml = &g_b.lay.mod[m];
            if (strcmp(ml->name, "main") != 0) {
                continue;
            }
            char why[96];
            if (o2n_bind_install((uint8_t *)(uintptr_t)(g_b.src + ml->offset), ml->hdr.seg[0].size, g_b.dst + ml->offset, &t,
                                 gi->bind_fast == 2 ? O2N_BIND_ALL : 0, why, sizeof(why))) {
                if (gi->gpu_cut) { /* (sf442) */
                    g_o2n_cut_on = gi->gpu_cut;
                    O2N_INFO("%-8s the frame's long command buffer goes to the replay in pieces (gpu_cut %s)", ml->name, gi->gpu_cut == 2 ? "early" : "any");
                }
                if (gi->rhi_keep == 2) { /* (sf335) */
                    g_o2n_keep_on |= 3u;
                    O2N_INFO("%-8s what the recording has bound already is not recorded again (rhi_keep on)", ml->name);
                }
                O2N_INFO("%-8s resource tables and constants that are bound already are left out (bind_fast %s)", ml->name,
                         gi->bind_fast == 2 ? "on" : "loaded, off until poked");
            } else {
                O2N_ERR("%-8s bind_fast: %s; the game's own functions stay", ml->name, why);
            }
        }
        /* P3R fork (sf181), page_cache: the game's function that makes room before pages are mapped goes through pagecache.c.
           Another word at a place is another build of the game: the feature stays off. */
        for (uint32_t m = 0; m < g_b.lay.count && wrc == 0 && gi->page_cache; m++) {
            const O2nModuleLayout *ml = &g_b.lay.mod[m];
            const O2nPatch *g = &gi->page_cache_at;
            if (strcmp(ml->name, g->module) != 0) {
                continue;
            }
            uint8_t *img = (uint8_t *)(uintptr_t)(g_b.src + ml->offset);
            char why[96] = "not in its text";
            uint64_t orig = 0;
            if (g->offset + 4u < ml->hdr.seg[0].size && gi->page_cache_evict + 4u < ml->hdr.seg[0].size) {
                const uint32_t have = o2n_rd32(img + g->offset), first = o2n_rd32(img + gi->page_cache_evict);
                if (have != g->old_word) {
                    o2n_snprintf(why, sizeof(why), "the word there is 0x%08x, not 0x%08x", have, g->old_word);
                } else if (first != 0xd503237fu) { /* paciasp's sibling pacibsp: how every function of this game begins */
                    o2n_snprintf(why, sizeof(why), "no function begins at +0x%lx (0x%08x)", (unsigned long)gi->page_cache_evict, first);
                } else if (!o2n_hook_install_wrap_at(img, ml->hdr.seg[0].size, g_b.dst + ml->offset, &t, g->offset,
                                                     o2n_pagecache_target(), &orig, why, sizeof(why))) {
                    orig = 0;
                }
            }
            if (orig) {
                o2n_pagecache_set(orig, g_b.dst + ml->offset + gi->page_cache_evict, gi->page_cache_keep);
                O2N_INFO("%-8s the game's unused pages go back when less than %u MiB would stay free (page_cache +0x%x)", ml->name,
                         gi->page_cache_keep, g->offset);
            } else {
                O2N_ERR("%-8s page_cache +0x%x: %s; the feature stays off", ml->name, g->offset, why);
            }
        }
        /* P3R fork (sf194), pacing: the engine's time function goes through pacing.c. Another word there is another build: it stays off. */
        for (uint32_t m = 0; m < g_b.lay.count && wrc == 0 && gi->pacing; m++) {
            const O2nModuleLayout *ml = &g_b.lay.mod[m];
            const O2nPatch *g = &gi->pacing_at;
            if (strcmp(ml->name, g->module) != 0) {
                continue;
            }
            uint8_t *img = (uint8_t *)(uintptr_t)(g_b.src + ml->offset);
            char why[96] = "not in its text";
            uint64_t orig = 0;
            if (g->offset + 4u < ml->hdr.seg[0].size && gi->pacing_fixed < ml->size && gi->pacing_step + 8u <= ml->size) {
                const uint32_t have = o2n_rd32(img + g->offset);
                double step = 0;
                memcpy(&step, img + gi->pacing_step, sizeof(step));
                if (have != g->old_word) {
                    o2n_snprintf(why, sizeof(why), "the word there is 0x%08x, not 0x%08x", have, g->old_word);
                } else if (step != 1.0 / 30.0) { /* how the engine starts it */
                    o2n_snprintf(why, sizeof(why), "no fixed step of 1/30 s at +0x%lx", (unsigned long)gi->pacing_step);
                } else if (!o2n_hook_install_wrap_at(img, ml->hdr.seg[0].size, g_b.dst + ml->offset, &t, g->offset, o2n_pace_target(), &orig,
                                                     why, sizeof(why))) {
                    orig = 0;
                }
            }
            if (orig) {
                o2n_pace_ready(orig, g_b.dst + ml->offset + gi->pacing_fixed, g_b.dst + ml->offset + gi->pacing_step);
                o2n_pace_set(gi->pacing);
                O2N_INFO("%-8s the engine steps by the display's refreshes: %s (pacing +0x%x)", ml->name,
                         gi->pacing == 1u ? "on" : "loaded, off until switched", g->offset);
            } else {
                O2N_ERR("%-8s pacing +0x%x: %s; the feature stays off", ml->name, g->offset, why);
            }
        }
        for (uint32_t m = 0; m < g_b.lay.count && wrc == 0 && gi->pacing && gi->pacing_ui; m++) { /* (sf205) */
            const O2nModuleLayout *ml = &g_b.lay.mod[m];
            const O2nPatch *g = &gi->pacing_ui_at;
            if (strcmp(ml->name, g->module) != 0) {
                continue;
            }
            uint8_t *img = (uint8_t *)(uintptr_t)(g_b.src + ml->offset);
            char why[96] = "not in its text";
            uint64_t orig = 0;
            if (g->offset + 4u < ml->hdr.seg[0].size) {
                const uint32_t have = o2n_rd32(img + g->offset);
                if (have != g->old_word) {
                    o2n_snprintf(why, sizeof(why), "the word there is 0x%08x, not 0x%08x", have, g->old_word);
                } else if (!o2n_hook_install_wrap_at(img, ml->hdr.seg[0].size, g_b.dst + ml->offset, &t, g->offset,
                                                     o2n_pace_slate_target(), &orig, why, sizeof(why))) {
                    orig = 0;
                }
            }
            if (orig) {
                o2n_pace_slate_ready(orig);
                O2N_INFO("%-8s the interface's clock goes by the paced frames (pacing_ui +0x%x)", ml->name, g->offset);
            } else {
                O2N_ERR("%-8s pacing_ui +0x%x: %s; the interface keeps its own clock", ml->name, g->offset, why);
            }
        }
        /* P3R fork (sf223), previous_pose: both of the engine's functions, or neither. */
        for (uint32_t m = 0; m < g_b.lay.count && wrc == 0 && gi->previous_pose; m++) {
            const O2nModuleLayout *ml = &g_b.lay.mod[m];
            const O2nPatch *g = gi->previous_pose_at;
            if (strcmp(ml->name, g[0].module) != 0) {
                continue;
            }
            uint8_t *img = (uint8_t *)(uintptr_t)(g_b.src + ml->offset);
            char why[96] = "not in its text";
            uint64_t orig[2] = {0, 0};
            const uint64_t to[2] = {o2n_pose_target(), o2n_pose_bones_target()};
            bool sound = strcmp(g[0].module, g[1].module) == 0;
            for (uint32_t k = 0; k < 2u && sound; k++) {
                sound = g[k].offset + 4u < ml->hdr.seg[0].size;
                const uint32_t have = sound ? o2n_rd32(img + g[k].offset) : 0u;
                if (sound && have != g[k].old_word) {
                    o2n_snprintf(why, sizeof(why), "the word at +0x%x is 0x%08x, not 0x%08x", g[k].offset, have, g[k].old_word);
                    sound = false;
                }
            }
            /* The inner one first: alone it changes nothing. */
            if (sound && (!o2n_hook_install_wrap_at(img, ml->hdr.seg[0].size, g_b.dst + ml->offset, &t, g[1].offset, to[1], &orig[1], why, sizeof(why)) ||
                          !o2n_hook_install_wrap_at(img, ml->hdr.seg[0].size, g_b.dst + ml->offset, &t, g[0].offset, to[0], &orig[0], why, sizeof(why)))) {
                orig[0] = 0;
            }
            if (orig[1]) {
                o2n_pose_ready(orig[0], orig[1]);
            }
            if (orig[0] && gi->previous_pose_n > 2u) { /* (sf349t) */
                uint64_t params = 0;
                const uint32_t have = strcmp(g[2].module, ml->name) == 0 && g[2].offset + 4u < ml->hdr.seg[0].size ? o2n_rd32(img + g[2].offset) : 0u;
                if (have != g[2].old_word) {
                    O2N_ERR("%-8s previous_pose +0x%x: the word there is 0x%08x, not 0x%08x; what turns at once keeps its half way", ml->name, g[2].offset, have, g[2].old_word);
                } else if (!o2n_hook_install_wrap_at(img, ml->hdr.seg[0].size, g_b.dst + ml->offset, &t, g[2].offset, o2n_pose_params_target(), &params, why, sizeof(why))) {
                    O2N_ERR("%-8s previous_pose +0x%x: %s; what turns at once keeps its half way", ml->name, g[2].offset, why);
                } else {
                    o2n_pose_params_ready(params);
                    O2N_INFO("%-8s what turns at once has no half way (previous_pose +0x%x)", ml->name, g[2].offset);
                }
            }
            if (orig[0]) {
                g_o2n_pose_on = gi->previous_pose == 1u;
                O2N_INFO("%-8s a mesh's motion goes by the pose of its last picture: %s (previous_pose +0x%x, +0x%x)", ml->name,
                         g_o2n_pose_on ? "on" : "loaded, off until switched", g[0].offset, g[1].offset);
            } else {
                O2N_ERR("%-8s previous_pose +0x%x: %s; the engine keeps its own way", ml->name, g[0].offset, why);
            }
        }
        /* P3R fork (sf252), nav_behind */
        for (uint32_t m = 0; m < g_b.lay.count && wrc == 0 && gi->nav_behind; m++) {
            const O2nModuleLayout *ml = &g_b.lay.mod[m];
            const O2nPatch *g = &gi->nav_behind_at;
            if (strcmp(ml->name, g->module) != 0) {
                continue;
            }
            uint8_t *img = (uint8_t *)(uintptr_t)(g_b.src + ml->offset);
            char why[96] = "not in its text";
            uint64_t orig = 0;
            const uint32_t have = g->offset + 4u < ml->hdr.seg[0].size ? o2n_rd32(img + g->offset) : 0u;
            if (have && have != g->old_word) {
                o2n_snprintf(why, sizeof(why), "the word there is 0x%08x, not 0x%08x", have, g->old_word);
            } else if (have) {
                (void)o2n_hook_install_wrap_at(img, ml->hdr.seg[0].size, g_b.dst + ml->offset, &t, g->offset, o2n_nav_target(), &orig, why, sizeof(why));
            }
            if (orig) {
                o2n_nav_ready(orig);
                g_o2n_nav_behind = 46u;
                O2N_INFO("%-8s the navigation is built behind the frame's workers (nav_behind +0x%x)", ml->name, g->offset);
            } else {
                O2N_ERR("%-8s nav_behind +0x%x: %s; the navigation is built as the engine has it", ml->name, g->offset, why);
            }
        }
        /* P3R fork (sf271), keep_targets */
        for (uint32_t m = 0; m < g_b.lay.count && wrc == 0 && gi->keep_targets; m++) {
            const O2nModuleLayout *ml = &g_b.lay.mod[m];
            const O2nPatch *g = &gi->keep_targets_at;
            if (strcmp(ml->name, g->module) != 0) {
                continue;
            }
            uint8_t *img = (uint8_t *)(uintptr_t)(g_b.src + ml->offset);
            char why[96] = "not in its text";
            uint64_t orig = 0;
            const uint32_t have = g->offset + 4u < ml->hdr.seg[0].size ? o2n_rd32(img + g->offset) : 0u;
            if (have && have != g->old_word) {
                o2n_snprintf(why, sizeof(why), "the word there is 0x%08x, not 0x%08x", have, g->old_word);
            } else if (have) {
                (void)o2n_hook_install_wrap_at(img, ml->hdr.seg[0].size, g_b.dst + ml->offset, &t, g->offset, o2n_rt_target(), &orig, why, sizeof(why));
            }
            if (orig) {
                o2n_rt_ready(orig);
                O2N_INFO("%-8s the scene's targets stay in the engine's pool while the pause menu is open (keep_targets +0x%x)", ml->name, g->offset);
                /* (sf584) pacibsp; sub sp, sp, #0x80; stp x29, x30, [sp, #0x20]; ...; str w0, [sp, #0xc]: its one argument */
                const uint32_t f = g->offset - O2N_RT_FLUSH_FROM_EMPTY;
                if (o2n_rd32(img + f) == 0xd503237fu && o2n_rd32(img + f + 4u) == 0xd10203ffu && o2n_rd32(img + f + 8u) == 0xa9027bfdu && o2n_rd32(img + f + 0x28u) == 0xb9000fe0u &&
                    o2n_rd32(img + f + 0x108u) == 0xf9478100u /* ldr x0, [x8, #0xf00]: GDynamicRHI */ && o2n_rd32(img + f + O2N_RT_RELEASE) == 0x39421008u /* ldrb w8, [x0, #0x84] */) {
                    o2n_rt_flush_ready(g_b.dst + ml->offset + f);
                } else {
                    O2N_ERR("%-8s what deletes the engine's old targets is not at +0x%x: they go when the engine lets them", ml->name, f);
                }
            } else {
                O2N_ERR("%-8s keep_targets +0x%x: %s; the pool is emptied as the engine has it", ml->name, g->offset, why);
            }
        }
        /* P3R fork (7.32), sounds of mods */
        char snd_dir[O2N_PATH_MAX];
        snprintf(snd_dir, sizeof(snd_dir), "%s/%s", O2N_GAMES_DIR, game);
        if (o2n_title()) {
            o2n_mods_start(snd_dir); /* here already: a mod may want words of the program to be others */
        }
        for (uint32_t m = 0; m < g_b.lay.count && wrc == 0; m++) {
            if (strcmp(g_b.lay.mod[m].name, "main") == 0 && o2n_title()) {
                o2n_mods_words((uint8_t *)(uintptr_t)(g_b.src + g_b.lay.mod[m].offset), g_b.lay.mod[m].hdr.seg[0].size);
            }
            if (strcmp(g_b.lay.mod[m].name, "main") == 0 && o2n_title() && o2n_sounds_there(snd_dir)) {
                sounds_put(&g_b.lay.mod[m], &t);
            }
            if (strcmp(g_b.lay.mod[m].name, "main") == 0) {
                films_put(&g_b.lay.mod[m], &t);
            }
            if (strcmp(g_b.lay.mod[m].name, "main") == 0 && o2n_title()) {
                voices_put(&g_b.lay.mod[m]);
            }
            if (strcmp(g_b.lay.mod[m].name, "main") == 0 && o2n_title() && gi->port_menu) {
                quick_put(&g_b.lay.mod[m], o2n_pm_saved(snd_dir, "quick", 0) == 1u);
            }
        }
        /* P3R fork (7.32), what mods change in the game's own things: nothing is wrapped when no mod asks for it */
        char obj_dir[O2N_PATH_MAX];
        snprintf(obj_dir, sizeof(obj_dir), "%s/%s", O2N_GAMES_DIR, game);
        for (uint32_t m = 0; m < g_b.lay.count && wrc == 0 && gi->objects && o2n_title() && o2n_objects_there(obj_dir); m++) {
            const O2nModuleLayout *ml = &g_b.lay.mod[m];
            const O2nPatch *g = &gi->objects_at;
            if (strcmp(ml->name, g->module) != 0) {
                continue;
            }
            uint8_t *img = (uint8_t *)(uintptr_t)(g_b.src + ml->offset);
            char why[96] = "";
            uint64_t orig = 0;
            const char *const other = o2n_objects_look(img, ml->hdr.seg[0].size, g->offset);
            if (!other) {
                (void)o2n_hook_install_wrap_at(img, ml->hdr.seg[0].size, g_b.dst + ml->offset, &t, g->offset, o2n_objects_target(), &orig, why, sizeof(why));
            }
            if (orig) {
                o2n_objects_ready(orig, g_b.dst + ml->offset + g->offset);
                int64_t from;
                uint64_t to, own;
                for (uint32_t k = 0; o2n_objects_also(k, &from, &to); k++) {
                    if (o2n_hook_install_wrap_at(img, ml->hdr.seg[0].size, g_b.dst + ml->offset, &t, (uint32_t)((int64_t)g->offset + from), to, &own, why, sizeof(why))) {
                        o2n_objects_also_ready(k, own);
                    } else {
                        O2N_ERR("%-8s objects, %u: %s", ml->name, k, why);
                    }
                }
                O2N_INFO("%-8s mods can change the game's own things (objects +0x%x)", ml->name, g->offset);
            } else {
                O2N_ERR("%-8s objects +0x%x: %s%s; mods change nothing", ml->name, g->offset, other ? "another function for " : "", other ? other : why);
            }
        }
        /* P3R fork (7.32), cheats */
        for (uint32_t m = 0; m < g_b.lay.count && wrc == 0 && gi->cheats; m++) {
            const O2nModuleLayout *ml = &g_b.lay.mod[m];
            const O2nPatch *g = &gi->cheats_at;
            if (strcmp(ml->name, g->module) != 0) {
                continue;
            }
            uint8_t *img = (uint8_t *)(uintptr_t)(g_b.src + ml->offset);
            char why[96] = "";
            uint64_t orig = 0;
            const char *const other = o2n_cheats_look(img, ml->hdr.seg[0].size, g->offset);
            if (!other) {
                (void)o2n_hook_install_wrap_at(img, ml->hdr.seg[0].size, g_b.dst + ml->offset, &t, g->offset, o2n_cheats_target(), &orig, why, sizeof(why));
            }
            if (orig) {
                o2n_cheats_ready(orig, g_b.dst + ml->offset + g->offset);
                int64_t from;
                uint64_t to, own;
                for (uint32_t k = 0; o2n_cheats_also(k, &from, &to); k++) {
                    if (o2n_hook_install_wrap_at(img, ml->hdr.seg[0].size, g_b.dst + ml->offset, &t, (uint32_t)((int64_t)g->offset + from), to, &own, why, sizeof(why))) {
                        o2n_cheats_also_ready(k, own);
                    } else {
                        O2N_ERR("%-8s cheats, %u: %s", ml->name, k, why);
                    }
                }
                O2N_INFO("%-8s the port menu has a page Cheats (cheats +0x%x)", ml->name, g->offset);
            } else {
                O2N_ERR("%-8s cheats +0x%x: %s%s; no page Cheats", ml->name, g->offset, other ? "another function for " : "", other ? other : why);
            }
        }
        /* P3R fork (7.32), what some mods' own programs do */
        for (uint32_t m = 0; m < g_b.lay.count && wrc == 0 && o2n_title(); m++) {
            const O2nModuleLayout *ml = &g_b.lay.mod[m];
            uint8_t *img = (uint8_t *)(uintptr_t)(g_b.src + ml->offset);
            for (uint32_t k = 0; k < O2N_OWN_N && strcmp(ml->name, "main") == 0; k++) {
                char why[96] = "";
                uint64_t orig = 0;
                const char *other = NULL;
                const uint32_t at = o2n_own_look(k, img, ml->hdr.seg[0].size, &other);
                if (at && !other) {
                    (void)o2n_hook_install_wrap_at(img, ml->hdr.seg[0].size, g_b.dst + ml->offset, &t, at, o2n_own_target(k), &orig, why, sizeof(why));
                }
                if (orig) {
                    o2n_own_ready(k, orig, g_b.dst + ml->offset);
                    O2N_INFO("%-8s a mod's wish %u: +0x%x", ml->name, k, at);
                } else if (at) {
                    O2N_ERR("%-8s a mod's wish %u, +0x%x: %s%s", ml->name, k, at, other ? "another function for " : "", other ? other : why);
                }
            }
        }
        /* P3R fork (sf440), targets_floor */
        for (uint32_t m = 0; m < g_b.lay.count && wrc == 0 && gi->targets_floor; m++) {
            const O2nModuleLayout *ml = &g_b.lay.mod[m];
            const O2nPatch *g = &gi->targets_floor_at;
            if (strcmp(ml->name, g->module) != 0) {
                continue;
            }
            uint8_t *img = (uint8_t *)(uintptr_t)(g_b.src + ml->offset);
            char why[96] = "not in its text";
            uint64_t orig = 0;
            const uint32_t have = g->offset + 4u < ml->hdr.seg[0].size ? o2n_rd32(img + g->offset) : 0u;
            if (have && have != g->old_word) {
                o2n_snprintf(why, sizeof(why), "the word there is 0x%08x, not 0x%08x", have, g->old_word);
            } else if (have) {
                (void)o2n_hook_install_wrap_at(img, ml->hdr.seg[0].size, g_b.dst + ml->offset, &t, g->offset, o2n_rt_size_target(), &orig, why, sizeof(why));
            }
            if (orig) {
                o2n_rt_size_ready(orig);
                O2N_INFO("%-8s the scene's targets are never smaller than 1280 x 720 (targets_floor +0x%x)", ml->name, g->offset);
            } else {
                O2N_ERR("%-8s targets_floor +0x%x: %s; the targets' size is the engine's", ml->name, g->offset, why);
            }
        }
        (void)o2n_soundpack_start(); /* (7.32) the engine may ask for a packed sound as soon as fast_unpack is in */
        /* P3R fork (sf544), fast_unlock, fast_unpack; each works alone. */
        bool unpacks = false;
        for (uint32_t i = 0; i < g_b.lay.count * 2u && wrc == 0; i++) {
            const O2nModuleLayout *ml = &g_b.lay.mod[i % g_b.lay.count];
            const uint32_t k = i / g_b.lay.count;
            const O2nPatch *g = &gi->unpack_at[k];
            if (!gi->unpack[k] || strcmp(ml->name, g->module) != 0) {
                continue;
            }
            uint8_t *img = (uint8_t *)(uintptr_t)(g_b.src + ml->offset);
            char why[96] = "not in its text";
            uint64_t orig = 0;
            const uint32_t have = g->offset + 4u < ml->hdr.seg[0].size ? o2n_rd32(img + g->offset) : 0u;
            if (have && have != g->old_word) {
                o2n_snprintf(why, sizeof(why), "the word there is 0x%08x, not 0x%08x", have, g->old_word);
            } else if (have) {
                (void)o2n_hook_install_wrap_at(img, ml->hdr.seg[0].size, g_b.dst + ml->offset, &t, g->offset, o2n_up_target(k), &orig, why, sizeof(why));
            }
            if (orig) {
                o2n_up_ready(k, orig);
                O2N_INFO("%-8s the game's files are %s (%s +0x%x)", ml->name, k ? "unpacked by libdeflate" : "unlocked by the processor's own instructions", k ? "fast_unpack" : "fast_unlock", g->offset);
            } else {
                O2N_ERR("%-8s %s +0x%x: %s; the engine does it as ever", ml->name, k ? "fast_unpack" : "fast_unlock", g->offset, why);
            }
            unpacks |= k && orig;
        }
        /* P3R fork (7.32), shader_stubs: only behind a fast_unpack that is in, which hands the records out */
        if (gi->stubs && unpacks && wrc == 0) {
            (void)(o2n_stubs_read(o2n_nvn_game_dir()) || o2n_stubs_read(obj_dir)); /* the title's own; a test's on the card where the title has none */
        }
        for (uint32_t m = 0; m < g_b.lay.count && wrc == 0 && gi->stubs && unpacks && o2n_stubs_target(); m++) {
            const O2nModuleLayout *ml = &g_b.lay.mod[m];
            const O2nPatch *g = &gi->stubs_at;
            if (strcmp(ml->name, g->module) != 0) {
                continue;
            }
            uint8_t *img = (uint8_t *)(uintptr_t)(g_b.src + ml->offset);
            char why[96] = "not in its text";
            uint64_t orig = 0;
            const uint32_t size = ml->hdr.seg[0].size;
            const uint32_t have = g->offset + 4u < size && gi->stubs_memory[0] + 4u < size && gi->stubs_memory[1] + 4u < size ? o2n_rd32(img + g->offset) : 0u;
            if (have && have != g->old_word) {
                o2n_snprintf(why, sizeof(why), "the word there is 0x%08x, not 0x%08x", have, g->old_word);
            } else if (have) {
                (void)o2n_hook_install_wrap_at(img, size, g_b.dst + ml->offset, &t, g->offset, o2n_stubs_target(), &orig, why, sizeof(why));
            }
            if (orig) {
                o2n_stubs_ready(orig, g_b.dst + ml->offset + gi->stubs_memory[0], g_b.dst + ml->offset + gi->stubs_memory[1]);
                O2N_INFO("%-8s the Switch 2's shader code does not stay in memory (shader_stubs +0x%x)", ml->name, g->offset);
            } else {
                O2N_ERR("%-8s shader_stubs +0x%x: %s; the Switch 2's shader code stays in memory", ml->name, g->offset, why);
            }
        }
        /* P3R fork (sf261, sf262, sf273), camera_step: the camera's, the hero's, the sticks'; each works alone. */
        for (uint32_t i = 0; i < g_b.lay.count * gi->camera_step && wrc == 0; i++) {
            const O2nModuleLayout *ml = &g_b.lay.mod[i % g_b.lay.count];
            const uint32_t k = i / g_b.lay.count;
            const O2nPatch *g = &gi->camera_step_at[k];
            if (strcmp(ml->name, g->module) != 0) {
                continue;
            }
            uint8_t *img = (uint8_t *)(uintptr_t)(g_b.src + ml->offset);
            char why[96] = "not in its text";
            uint64_t orig = 0;
            const uint32_t have = g->offset + 4u < ml->hdr.seg[0].size ? o2n_rd32(img + g->offset) : 0u;
            if (have && have != g->old_word) {
                o2n_snprintf(why, sizeof(why), "the word there is 0x%08x, not 0x%08x", have, g->old_word);
            } else if (have) {
                (void)o2n_hook_install_wrap_at(img, ml->hdr.seg[0].size, g_b.dst + ml->offset, &t, g->offset, o2n_cam_target(k), &orig, why, sizeof(why));
            }
            if (orig) {
                o2n_cam_ready(k, orig);
                O2N_INFO(k == 2u ? "%-8s the port can read the %s itself (camera_step +0x%x; the port menu's Controls row)" : "%-8s the %s can answer the stick at once (camera_step +0x%x; the port menu's Controls row)", ml->name,
                         k == 2u ? "sticks" : k ? "hero" : "camera", g->offset);
            } else {
                O2N_ERR("%-8s camera_step +0x%x: %s; the %s the game's own", ml->name, g->offset, why, k == 2u ? "sticks' dead zones stay" : k ? "hero's waits stay" : "camera's waits stay");
            }
        }
        /* P3R fork (sf245, sf246), collect_calm: both of the engine's functions, or neither. */
        for (uint32_t m = 0; m < g_b.lay.count && wrc == 0 && gi->collect_calm; m++) {
            const O2nModuleLayout *ml = &g_b.lay.mod[m];
            const O2nPatch *g = gi->collect_calm_at;
            if (strcmp(ml->name, g[0].module) != 0) {
                continue;
            }
            uint8_t *img = (uint8_t *)(uintptr_t)(g_b.src + ml->offset);
            char why[96] = "not in its text, or the time past its image";
            uint64_t orig[2] = {0, 0};
            const uint64_t to[2] = {o2n_gc_target(), o2n_gc_force_target()};
            bool sound = strcmp(g[0].module, g[1].module) == 0 && gi->collect_calm_time + 4u <= ml->size;
            for (uint32_t k = 0; k < 2u && sound; k++) {
                sound = g[k].offset + 4u < ml->hdr.seg[0].size;
                const uint32_t have = sound ? o2n_rd32(img + g[k].offset) : 0u;
                if (sound && have != g[k].old_word) {
                    o2n_snprintf(why, sizeof(why), "the word at +0x%x is 0x%08x, not 0x%08x", g[k].offset, have, g[k].old_word);
                    sound = false;
                }
            }
            /* The once-a-frame one first: alone it does what the engine does. */
            if (sound && (!o2n_hook_install_wrap_at(img, ml->hdr.seg[0].size, g_b.dst + ml->offset, &t, g[0].offset, to[0], &orig[0], why, sizeof(why)) ||
                          !o2n_hook_install_wrap_at(img, ml->hdr.seg[0].size, g_b.dst + ml->offset, &t, g[1].offset, to[1], &orig[1], why, sizeof(why)))) {
                orig[1] = 0;
            }
            if (orig[0]) {
                g_gc_fn[0] = orig[0];
                g_gc_fn[1] = orig[1];
                g_gc_base = g_b.dst + ml->offset;
                o2n_gc_ready(orig[0], orig[1], g_gc_base, 0);
            }
            if (orig[1]) {
                g_gc_time = g_gc_base + gi->collect_calm_time;
                for (uint32_t k = 0; k < O2N_GC_CALLERS; k++) {
                    g_o2n_gc_callers[k] = gi->collect_calm_callers[k];
                }
                g_o2n_gc_calm = gi->collect_calm == 1u;
                O2N_INFO("%-8s garbage is collected where nobody sees it: %s (collect_calm +0x%x, +0x%x)", ml->name, g_o2n_gc_calm ? "on" : "loaded, off until switched",
                         g[0].offset, g[1].offset);
            } else {
                O2N_ERR("%-8s collect_calm +0x%x: %s; the engine collects as it likes", ml->name, g[0].offset, why);
            }
        }
        /* The movie decoder (movie.c): all or nothing. */
        if (wrc == 0) {
            movie_hooks = install_movie(&t, rerr, sizeof(rerr));
            wrc = movie_hooks < 0 ? -1 : 0;
        }
        /* The nn::codec video decoder (vdec.c): all or nothing. */
        if (wrc == 0) {
            vdec_hooks = vdec_on ? install_vdec(&t, rerr, sizeof(rerr)) : 0;
            if (!vdec_on) {
                vdec_complete(true);
            }
            wrc = vdec_hooks < 0 ? -1 : 0;
        }
        /* The game's own debug print (game.ini game_log, o2n/gamelog.h), then
           the probes: after the other hooks, checked against the code as
           rewritten. */
        for (uint32_t i = 0; i < gi->game_log_count && wrc == 0; i++) {
            const O2nPatch *g = &gi->game_log[i];
            if (o2n_patch_is_nro(g->module)) {
                continue; /* ldr:ro installs it when the module loads */
            }
            wrc = install_at_entry("game_log", g, i, (uint64_t)(uintptr_t)o2n_game_log_entry,
                                   false, gi, &t, rerr, sizeof(rerr));
            if (wrc == 0) {
                O2N_INFO("game_log %s+0x%x: the game's debug print goes to the log (%s)",
                         g->module, g->offset, g->note[0] ? g->note : "no note");
            }
        }
        for (uint32_t i = 0; i < g_probe_n && wrc == 0; i++) {
            const O2nPatch *g = &g_probes[i];
            if (o2n_patch_is_nro(g->module)) {
                continue;
            }
            const char *what = i == g_gate_slot    ? "present_gate"
                               : i == g_load_slot  ? "scene_gpu_time"
                               : i == g_steps_slot ? "frame_steps"
                                                   : "probe";
            wrc = install_at_entry(what, g, i, (uint64_t)(uintptr_t)o2n_probe_entry, true, gi,
                                   &t, rerr, sizeof(rerr));
            if (wrc == 0) {
                O2N_INFO("%s %s+0x%x: installed (%s)", what, g->module, g->offset,
                         g->note[0] ? g->note : "no note");
            }
        }
        /* Vibration: the Switch 2 SDK sends Joy-Con 2 vibration commands (hid
           213 and 214) unless its "Nx compatible" mode is on, which only
           nn::hid::EnableVibrationNxCompatibleMode turns on; a Switch 1's hid
           has only the Nx commands (201, 206). The mode is one byte, set by
           the detail setter; it is set here in the image, before the game
           runs (the SDK's own call would go through the PLT, which the
           game's rtld resolves only at entry). */
        for (uint32_t m = 0; m < g_b.lay.count && wrc == 0; m++) {
            const O2nModuleLayout *ml = &g_b.lay.mod[m];
            uint8_t *img = (uint8_t *)(uintptr_t)(g_b.src + ml->offset);
            static const char k_vib[] = "_ZN2nn3hid6detail28SetVibrationNxCompatibleModeEb";
            if (!o2n_hook_find(img, ml->size, &ml->hdr, k_vib)) {
                continue;
            }
            uint64_t g = o2n_hook_setter_global(img, ml->size, ml->size, &ml->hdr, k_vib);
            if (g) {
                img[g] = 1;
                g_vib_flag = g_b.dst + ml->offset + g;
                O2N_INFO("%-8s vibration: Nx compatible mode on (flag at +0x%lx), so vibration "
                         "uses the Switch 1 hid commands",
                         ml->name, (unsigned long)g);
            } else {
                O2N_ERR("%-8s vibration: the Nx compatible mode setter has an unknown form; "
                        "vibration will send Switch 2 hid commands",
                        ml->name);
            }
        }
        /* The profile's code cave: fresh zero words at the end of what the
           patch area holds so far, 16-byte aligned. */
        uint32_t *cave = NULL;
        uint64_t cave_addr = 0;
        if (wrc == 0 && cave_bytes) {
            t.patch_used = O2N_ALIGN_UP(t.patch_used, 4);
            if (t.patch_used + cave_bytes / 4 > t.patch_cap) {
                o2n_snprintf(rerr, sizeof(rerr), "no room in the patch area for the cave (0x%x "
                             "bytes)", cave_bytes);
                wrc = -1;
            } else {
                cave = t.patch + t.patch_used;
                cave_addr = t.patch_addr + t.patch_used * 4;
                g_b.cave = cave_addr;
                g_b.cave_size = cave_bytes;
                memset(cave, 0, cave_bytes);
                O2N_INFO("patch cave: 0x%x bytes at patch+0x%lx", cave_bytes,
                         (unsigned long)(t.patch_used * 4));
                if (gi->code.count) {
                    O2N_INFO("patch cave: %u word(s) from code lines, %u branch(es)",
                             gi->code.count, gi->code.branch_count);
                }
                t.patch_used += cave_bytes / 4;
            }
        }
        /* The log reaches the card at each step from here to the game's
           entry, so a hang in boot shows where it stopped. */
        o2n_logfile_pump();
        /* Profile patches: last, so they are checked against the code as the
           game will run it. Those of an option set that is off are left out;
           the scene size words follow (o2n_patch_plan). */
        static O2nPatch use[O2N_PATCH_USE_MAX];
        O2nSceneChoice sc = {0};
        uint32_t ns = 0;
        o2n_scene_set_live_addr(o2n_nvn_live_addr());
        int nplan = wrc == 0 ? o2n_patch_plan(gi, cfg, &sc, use, O2N_PATCH_USE_MAX, &ns, rerr,
                                              sizeof(rerr))
                             : 0;
        uint32_t nuse = nplan > 0 ? (uint32_t)nplan : 0;
        /* Patch words a probe sits on are in the image already (install_at_entry). */
        nuse = drop_prewritten(use, nuse);
        /* Those of modules loaded at run time go to the ldr:ro service. */
        static O2nPatch nro_use[O2N_PATCH_USE_MAX];
        int nnro = nplan > 0 ? o2n_patch_split_nro(use, &nuse, nro_use, O2N_PATCH_USE_MAX) : 0;
        if (nnro > 0) {
            g_b.nro_patches = nro_use;
            g_b.nro_patch_count = (uint32_t)nnro;
            O2N_INFO("profile: %d patch word(s) wait for modules loaded at run time", nnro);
        }
        int code_clash = nplan > 0 ? o2n_code_clash(&gi->code, use, nuse) : -1;
        if (code_clash >= 0) {
            o2n_snprintf(rerr, sizeof(rerr), "cave+0x%x (%s): a code line sets that word too",
                         use[code_clash].offset, use[code_clash].note);
            nplan = -1;
        }
        if (nplan < 0) {
            wrc = -1;
        } else if (sc.on) {
            O2N_INFO("scene size: rendered at %ux%u, picture %ux%u (%s; the game's buffers "
                     "are made for the picture), %u site word(s)",
                     sc.rw, sc.rh, sc.pw, sc.ph,
                     sc.upscaler ? "upscaled by the game" : "stretched by the runtime",
                     (unsigned)ns);
            if (sc.dyn) {
                O2N_INFO("scene size: dynamic, aiming for %u fps, down to %ux%u; the game's "
                         "resolution controller may fill %u%% of each frame (scene_aim)",
                         sc.fps, sc.fw, sc.fh, (unsigned)sc.aim);
            } else if (!o2n_scene_dynamic(gi)) {
                O2N_INFO("scene size: fixed (the profile has no way to change it while the game "
                         "runs: no dyn site, no ranked size and no scene_gpu_time)");
            } else {
                O2N_INFO("scene size: fixed (dynamic resolution needs dynamic = on, an fps "
                         "limit and a floor below the render size)");
            }
        }
        /* Branch words, now that every module and the cave have addresses. */
        g_b.text = (BootText){cave_addr, cave_bytes};
        if (wrc == 0 &&
            o2n_patch_branches(use, nuse, boot_text, &g_b.text, rerr, sizeof(rerr)) < 0) {
            wrc = -1;
        }
        /* The code lines' words and branches, before the patches of the
           cave (which may not share a word with them). */
        if (wrc == 0 && cave &&
            o2n_code_place(&gi->code, cave, cave_bytes, boot_text, &g_b.text, rerr,
                           sizeof(rerr)) < 0) {
            wrc = -1;
        }
        bool patched[O2N_PATCH_USE_MAX] = {false};
        if (wrc == 0 && cave &&
            o2n_patch_apply((uint8_t *)cave, cave_bytes, 0, 0, O2N_PATCH_CAVE, use, nuse, patched,
                            rerr, sizeof(rerr)) < 0) {
            wrc = -1;
        }
        for (uint32_t m = 0; m < g_b.lay.count && wrc == 0; m++) {
            const O2nModuleLayout *ml = &g_b.lay.mod[m];
            if (o2n_patch_apply((uint8_t *)(uintptr_t)(g_b.src + ml->offset), ml->hdr.seg[0].size,
                                ml->hdr.seg[1].mem_off, ml->hdr.seg[1].size, ml->name, use, nuse,
                                patched, rerr, sizeof(rerr)) < 0) {
                wrc = -1;
            }
        }
        for (uint32_t i = 0; i < nuse && wrc == 0; i++) {
            if (!patched[i]) {
                o2n_snprintf(rerr, sizeof(rerr), "patch %s+0x%x: the game has no module %s",
                             use[i].module, use[i].offset, use[i].module);
                wrc = -1;
            }
        }
        if (wrc == 0) {
            rc = svcMapProcessCodeMemory(self, g_b.dst, g_b.src, g_b.lay.total_size);
        }
        virtmemUnlock();
        if (!g_b.dst) {
            FAIL("no free code region for 0x%lx bytes", (unsigned long)g_b.lay.total_size);
        }
        if (wrc != 0) {
            FAIL("rewrite: %s", rerr);
        }
        O2N_INFO("rewrite done: %zu patch words used of %zu (rewrite+map %lu ms)", t.patch_used,
                 t.patch_cap, (unsigned long)(armTicksToNs(armGetSystemTick() - t0) / 1000000));
        o2n_logfile_pump();
        if (R_FAILED(rc)) {
            FAIL("MapProcessCodeMemory(0x%lx, 0x%lx bytes): 0x%x", (unsigned long)g_b.dst,
                 (unsigned long)g_b.lay.total_size, rc);
        }
        g_b.code_mapped = true;
    }
    /* Its worker thread: libnx's threadCreate takes virtmemLock, so after
       the block above. */
    if (movie_hooks > 0) {
        o2n_movie_start();
    }
    if (vdec_hooks > 0) {
        o2n_vdec_start();
    }
    o2n_refresh_setup(gi->refresh_test[0], gi->refresh_test[1], gi->refresh_test[2]); /* P3R fork (sf77) */
    if (gi->cpu_profile[2]) {
        o2n_cpuprof_start(gi->cpu_profile[0], gi->cpu_profile[1], gi->cpu_profile[2]);
    }
    for (uint32_t m = 0; m < g_b.lay.count; m++) {
        const O2nModuleLayout *ml = &g_b.lay.mod[m];
        rc = o2n_loader_protect_module(g_b.dst + ml->offset, &ml->hdr, ml->size);
        if (R_FAILED(rc)) {
            FAIL("permissions for %s: 0x%x", ml->name, rc);
        }
        O2N_INFO("mapped %-8s at 0x%lx", ml->name, (unsigned long)(g_b.dst + ml->offset));
    }
    o2n_logfile_pump();
    rc = svcSetProcessMemoryPermission(self, g_b.dst + g_b.lay.patch_offset, g_b.lay.patch_size,
                                       Perm_Rx);
    if (R_FAILED(rc)) {
        FAIL("permissions for the patch area: 0x%x", rc);
    }

    virtmemLock();
    g_b.stack_dst = (uint64_t)(uintptr_t)virtmemFindStack(g_b.stack_size, STACK_GUARD);
    rc = g_b.stack_dst ? svcMapMemory((void *)(uintptr_t)g_b.stack_dst,
                                      (void *)(uintptr_t)g_b.stack_src, g_b.stack_size)
                       : MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
    virtmemUnlock();
    if (R_FAILED(rc)) {
        FAIL("map game stack: 0x%x", rc);
    }
    g_b.stack_mapped = true;

    /* Gate. */
    o2n_gate_reset();
    o2n_ipc_reset();
    o2n_ro_setup(&g_b.opt);
    o2n_ro_set_patches(g_b.nro_patches, g_b.nro_patch_count, boot_text, &g_b.text);
    o2n_ro_set_entries(gi->game_log, gi->game_log_count, g_probes, g_probe_n);
    o2n_ipc_set_language(gi->language);
    o2n_ipc_set_readable(o2n_gate_readable);
    o2n_ipc_set_writable(o2n_gate_writable);
    o2n_ipc_set_scratch(o2n_gpu_arena_alloc, ipc_scratch_free);
    o2n_ipc_set_commit(o2n_gate_commit);
    o2n_ipc_set_clock(uptime_ms);
    o2n_ipc_set_focus_hook(focus_changed);
    if (gi->language[0]) {
        O2N_INFO("%s: the game is told its language is %s (language)", O2N_GAME_INFO_NAME,
                 gi->language);
    }
    o2n_stall_set_dumps(gi->stall_dump, gi->stall_dump_count);
    o2n_game_log_set_peeks(gi->stall_dump, gi->stall_dump_count);
    o2n_probe_set(g_probes, g_probe_n, gi->probe_if, gi->probe_if_count);
    o2n_probe_set_gate(g_gate_slot, gi->present_gate_reg);
    o2n_probe_set_load(g_load_slot, gi->scene_gpu_time_reg);
    o2n_probe_set_steps(g_steps_slot, gi->frame_steps_reg);
    if (gi->has_scene_gpu_time) {
        O2nSceneChoice dc;
        bool dyn = o2n_scene_choice(gi, cfg, &dc) && dc.dyn;
        O2nSceneGpuHold hold = {gi->scene_gpu_over, gi->scene_gpu_under, gi->scene_gpu_hold,
                                gi->scene_gpu_over_n, gi->scene_gpu_under_n};
        /* The budget is the rate the frames can be shown at: with the
           present gate 1 in k refreshes, k at least the limit's (fps_limit
           20 with max2 shows 30); while the game runs, the rate shown then
           if that is lower (nvn_dk.c sgt_fps_now). */
        uint32_t fps = dc.fps;
        if (dyn && gi->has_present_gate) {
            fps = 60u / o2n_pgate_k_min(dc.fps, gi->present_gate_kmax);
        } else if (dyn && gi->has_frame_steps) {
            fps = 60u / o2n_pgate_k_min(dc.fps, gi->frame_steps_kmax);
        }
        o2n_nvn_scene_gpu_time_setup(dyn ? fps : 0, dc.aim, &hold);
        O2N_INFO("%s: scene GPU time at %s+0x%x (x%u): %s; hold: %s", O2N_GAME_INFO_NAME,
                 gi->scene_gpu_time.module, gi->scene_gpu_time.offset, gi->scene_gpu_time_reg,
                 dyn ? "the game's resolution controller gets the GPU time of the shown frames"
                     : "left to the game (dynamic resolution is off)",
                 hold.over_n ? "after the frames the controller acts on" : "none");
    }
    if (o2n_scene_live(gi)) {
        /* The runtime's own resolution controller: the live scene size
           starts at the render size; with dynamic resolution the scene GPU
           time figure moves it (no hook: the controller is the runtime's). */
        O2nSceneChoice lc;
        bool dyn = o2n_scene_choice(gi, cfg, &lc) && lc.dyn;
        o2n_nvn_live_setup(lc.rw, lc.rh, lc.fw, lc.fh, gi->scene_step_w, gi->scene_step_h, dyn);
        if (dyn && !gi->has_scene_gpu_time) {
            uint32_t fps = lc.fps;
            if (gi->has_present_gate) {
                fps = 60u / o2n_pgate_k_min(lc.fps, gi->present_gate_kmax);
            } else if (gi->has_frame_steps) {
                fps = 60u / o2n_pgate_k_min(lc.fps, gi->frame_steps_kmax);
            }
            o2n_nvn_scene_gpu_time_setup(fps, lc.aim, NULL);
        }
        if (dyn) {
            O2N_INFO("%s: live scene size: from %ux%u down to %ux%u in %ux%u steps, by the "
                     "runtime from the GPU time of the shown frames (aiming for %u fps, %u%% of "
                     "each frame)",
                     O2N_GAME_INFO_NAME, lc.rw, lc.rh, lc.fw, lc.fh, gi->scene_step_w,
                     gi->scene_step_h, lc.fps, lc.aim);
        } else {
            O2N_INFO("%s: live scene size: %ux%u, fixed (dynamic resolution is off)",
                     O2N_GAME_INFO_NAME, lc.rw, lc.rh);
        }
    }
    if (gi->has_present_gate) {
        o2n_nvn_pgate_setup(cfg->fps_limit, gi->present_gate_kmax, gi->present_gate_keep,
                            gi->present_gate_keep_n);
        uint32_t kmax = o2n_pgate_k_max(gi->present_gate_kmax);
        uint32_t k = o2n_pgate_k_min(cfg->fps_limit, kmax);
        O2N_INFO("%s: present gate at %s+0x%x (w%u): the runtime picks the frames shown, 1 in "
                 "%u to 1 in %u (fps_limit %u)",
                 O2N_GAME_INFO_NAME, gi->present_gate.module, gi->present_gate.offset,
                 gi->present_gate_reg, k, kmax, cfg->fps_limit);
        if (gi->present_gate_keep_n) {
            O2N_INFO("%s: frames not shown run only copies, synchronisation, state and the %u "
                     "compute shader(s) of present_gate_keep",
                     O2N_GAME_INFO_NAME, gi->present_gate_keep_n);
        }
    }
    if (gi->has_frame_steps) {
        o2n_nvn_frame_steps_setup(cfg->fps_limit, gi->frame_steps_kmax);
        uint32_t kmax = o2n_pgate_k_max(gi->frame_steps_kmax);
        O2N_INFO("%s: frame steps at %s+0x%x (x%u): the runtime gives each such frame its steps "
                 "of the game, %u to %u, and holds it for %u refresh(es) (fps_limit %u)",
                 O2N_GAME_INFO_NAME, gi->frame_steps.module, gi->frame_steps.offset,
                 gi->frame_steps_reg, o2n_pgate_k_min(cfg->fps_limit, kmax), kmax,
                 o2n_pgate_k_min(cfg->fps_limit, kmax), cfg->fps_limit);
    }
    o2n_stall_set_samples(gi->stall_sample_s[0], gi->stall_sample_s[1]);
    o2n_nvn_set_discard_pool(gi->nvn_discard_pool);
    o2n_nvn_set_barrier_l2(gi->barrier_l2);
    o2n_nvn_set_barrier_elide(gi->barrier_elide);
    o2n_nvn_set_barrier_merge(gi->barrier_merge);
    if (gi->barrier_merge != O2N_BARRIER_MERGE_OFF) {
        O2N_INFO("%s: game barriers with only state binds between them are merged%s "
                 "(gpu_barrier_merge %s)",
                 O2N_GAME_INFO_NAME,
                 gi->barrier_merge == O2N_BARRIER_MERGE_ON ? "" : ", in turns (alternate)",
                 gi->barrier_merge == O2N_BARRIER_MERGE_ON ? "on" : "alternate");
    }
    o2n_nvn_set_compute_inval(gi->compute_inval);
    if (gi->compute_inval != O2N_COMPUTE_INVAL_ON) {
        O2N_INFO("%s: barriers after compute work invalidate the texture and shader caches %s "
                 "(gpu_compute_inval %s)",
                 O2N_GAME_INFO_NAME,
                 gi->compute_inval == O2N_COMPUTE_INVAL_OFF ? "only when the game asks"
                                                            : "in turns",
                 gi->compute_inval == O2N_COMPUTE_INVAL_OFF ? "off" : "alternate");
    }
    if (gi->barrier_elide != O2N_BARRIER_ELIDE_OFF) {
        O2N_INFO("%s: game barriers that wait for idle after draws into the same targets are held "
                 "back%s (gpu_barrier_elide %s)",
                 O2N_GAME_INFO_NAME,
                 gi->barrier_elide == O2N_BARRIER_ELIDE_ON ? "" : ", in turns (alternate)",
                 gi->barrier_elide == O2N_BARRIER_ELIDE_ON ? "on" : "alternate");
    }
    o2n_nvn_set_bind_cache(gi->bind_cache);
    if (gi->bind_cache != O2N_BIND_CACHE_OFF) {
        O2N_INFO("%s: draws send only the graphics bindings that changed%s (gpu_bind_cache %s)",
                 O2N_GAME_INFO_NAME,
                 gi->bind_cache == O2N_BIND_CACHE_ON ? "" : ", in turns (alternate)",
                 gi->bind_cache == O2N_BIND_CACHE_ON ? "on" : "alternate");
    }
    o2n_nvn_set_gs_fold(gi->gs_fold);
    if (gi->gs_fold != O2N_GS_FOLD_OFF) {
        O2N_INFO("%s: draws through pass-through geometry shaders with a recipe go out once "
                 "per viewport with no geometry stage%s, once the GPU test shows the layer "
                 "register at work (gpu_gs_fold %s)",
                 O2N_GAME_INFO_NAME,
                 gi->gs_fold == O2N_GS_FOLD_ON ? "" : ", in turns (alternate)",
                 gi->gs_fold == O2N_GS_FOLD_ON ? "on" : "alternate");
    }
    g_o2n_lock_spin_mode = gi->lock_spin;
    g_o2n_lock_spin_on = gi->lock_spin == O2N_LOCK_SPIN_ON;
    if (gi->lock_spin != O2N_LOCK_SPIN_OFF) {
        O2N_INFO("%s: before the kernel's wait for a game lock, the call gate checks the lock "
                 "for %u us in case its owner frees it%s (lock_spin %s)",
                 O2N_GAME_INFO_NAME, O2N_LOCK_SPIN_NS / 1000u,
                 gi->lock_spin == O2N_LOCK_SPIN_ON ? "" : ", in turns (alternate)",
                 gi->lock_spin == O2N_LOCK_SPIN_ON ? "on" : "alternate");
    }
    g_o2n_nvn_cmd_remember = gi->nvn_command_ask == O2N_NVN_ASK_REMEMBER;
    if (g_o2n_nvn_cmd_remember) {
        O2N_INFO("%s: when the game sets up a command buffer again, its first ask for command "
                 "memory is for what the last round wrote, up to %u KiB (nvn_command_ask "
                 "remember)",
                 O2N_GAME_INFO_NAME, O2N_NVN_REMEMBER_MAX >> 10);
    }
    if (gi->swapchain_images) {
        o2n_nvn_set_swapchain_images(gi->swapchain_images);
        O2N_INFO("%s: gpu_swapchain_images: %u (screen images, whatever number of textures "
                 "the game's window has)",
                 O2N_GAME_INFO_NAME, gi->swapchain_images);
    }
    o2n_nvn_set_present_pacing(gi->present_pacing);
    if (gi->present_pacing) {
        O2N_INFO("%s: after each present the presenting thread sleeps while the present's wait "
                 "for a swapchain image allows it, so the next frame begins later "
                 "(present_pacing on)",
                 O2N_GAME_INFO_NAME);
    }
    if (gi->nvn_command_min && gi->nvn_command_min != O2N_NVN_CMD_MIN_DEFAULT) {
        o2n_nvn_set_command_min(gi->nvn_command_min);
        g_o2n_nvn_cmd_min = gi->nvn_command_min;
        O2N_INFO("%s: the device's least command memory is %u bytes, and the runtime asks the "
                 "game's command memory callback for at least that (nvn_command_min; the "
                 "Switch 2 driver's is %u)",
                 O2N_GAME_INFO_NAME, gi->nvn_command_min, O2N_NVN_CMD_MIN_DEFAULT);
    }
    g_o2n_nvn_cmd_spill_alt = gi->nvn_command_ask == O2N_NVN_ASK_ALTERNATE;
    g_o2n_nvn_cmd_spill = gi->nvn_command_ask == O2N_NVN_ASK_SPILL || g_o2n_nvn_cmd_spill_alt;
    if (g_o2n_nvn_cmd_spill) {
        o2n_gpu_arena_spill_hooks();
        O2N_INFO("%s: a command buffer the game finalized and set up again goes on in the "
                 "runtime's own memory when its command or control memory runs out, instead of "
                 "the game's memory callback%s (nvn_command_ask %s)",
                 O2N_GAME_INFO_NAME, g_o2n_nvn_cmd_spill_alt ? ", in turns" : "",
                 g_o2n_nvn_cmd_spill_alt ? "alternate" : "spill");
    }
    o2n_nvn_set_async_submit(!gi->async_submit_off);
    if (gi->async_submit_off) {
        O2N_INFO("%s: each submit, queue fence, queue wait and present waits for the service "
                 "thread (gpu_async_submit off)",
                 O2N_GAME_INFO_NAME);
    }
    o2n_nvn_set_render_cond(gi->render_cond);
    if (gi->render_cond != O2N_RENDER_COND_ON) {
        O2N_INFO("%s: the game's conditional rendering %s (gpu_render_condition %s)",
                 O2N_GAME_INFO_NAME,
                 gi->render_cond == O2N_RENDER_COND_OFF
                     ? "is off: everything is drawn"
                     : "is on and off in turns (alternate)",
                 gi->render_cond == O2N_RENDER_COND_OFF ? "off" : "alternate");
    }
    o2n_nvn_set_sync_ahead(gi->sync_ahead);
    if (gi->sync_ahead != O2N_SYNC_AHEAD_OFF) {
        O2N_INFO("%s: sync waits of frames that are not shown are answered before the GPU "
                 "is done%s (gpu_sync_ahead %s)",
                 O2N_GAME_INFO_NAME,
                 gi->sync_ahead == O2N_SYNC_AHEAD_ON ? "" : ", in turns (alternate)",
                 gi->sync_ahead == O2N_SYNC_AHEAD_ON ? "on" : "alternate");
    }
    o2n_nvn_set_clear_skip(gi->clear_skip);
    if (gi->clear_skip != O2N_CLEAR_SKIP_ON) {
        O2N_INFO("%s: repeated clears are %s (gpu_clear_skip %s)", O2N_GAME_INFO_NAME,
                 gi->clear_skip == O2N_CLEAR_SKIP_OFF ? "sent" : "left out in turns (alternate)",
                 gi->clear_skip == O2N_CLEAR_SKIP_OFF ? "off" : "alternate");
    }
    o2n_nvn_set_tiled_cache(gi->tiled_cache);
    if (gi->tiled_cache != O2N_TILED_CACHE_OFF) {
        O2N_INFO("%s: the game's tiled cache actions reach the GPU%s (gpu_tiled_cache %s)",
                 O2N_GAME_INFO_NAME,
                 gi->tiled_cache == O2N_TILED_CACHE_ON ? "" : ", in turns (alternate)",
                 gi->tiled_cache == O2N_TILED_CACHE_ON ? "on" : "alternate");
    }
    o2n_nvn_set_clock_line(gi->clock_line);
    o2n_nvn_set_compression(gi->compression);
    if (gi->compression == O2N_COMPRESSION_ON) {
        O2N_INFO("%s: the game's compressible render targets get the GPU's compression "
                 "(gpu_compression on)",
                 O2N_GAME_INFO_NAME);
    }
    o2n_nvn_set_zcull(gi->zcull);
    if (gi->zcull == O2N_ZCULL_OFF) {
        O2N_INFO("%s: the game's GPU queues are made without zcull (gpu_zcull off)",
                 O2N_GAME_INFO_NAME);
    }
    o2n_nvn_set_mark_targets(gi->mark_targets);
    if (gi->mark_targets != O2N_MARK_TARGETS_OFF) {
        O2N_INFO("%s: window texture passes get magenta and cyan squares and a vertex probe%s "
                 "(a diagnostic; gpu_mark_targets %s)",
                 O2N_GAME_INFO_NAME,
                 gi->mark_targets == O2N_MARK_TARGETS_NOBLEND ? ", and draw without blending" : "",
                 gi->mark_targets == O2N_MARK_TARGETS_NOBLEND ? "noblend" : "on");
    }
    o2n_nvn_set_cached_pools(gi->cached_pools);
    O2N_INFO("%s: the game's CPU-cached memory pools are %s for the CPU in their GPU memory "
             "blocks (gpu_cached_pools %s)",
             O2N_GAME_INFO_NAME,
             gi->cached_pools == O2N_CACHED_POOLS_CACHED ? "cached" : "uncached",
             gi->cached_pools == O2N_CACHED_POOLS_CACHED ? "cached" : "uncached");
    o2n_nvn_set_dither(gi->dither);
    o2n_nvn_set_timestamps(gi->timestamps);
    {
        uint64_t from[O2N_SHADER_SWAP_MAX], to[O2N_SHADER_SWAP_MAX];
        uint32_t n = 0;
        for (uint32_t i = 0; i < gi->shader_swap_count; i++) {
            const O2nShaderSwap *sw = &gi->shader_swap[i];
            bool on = !sw->option || o2n_option_on(gi, cfg, sw->option - 1u, NULL);
            O2N_INFO("%s: shader %016lx %s %016lx%s%s%s", O2N_GAME_INFO_NAME,
                     (unsigned long)sw->from, on ? "is loaded as" : "stays; not swapped for",
                     (unsigned long)sw->to, sw->option ? " (option " : "",
                     sw->option ? gi->option[sw->option - 1u].name : "", sw->option ? ")" : "");
            if (on) {
                from[n] = sw->from;
                to[n++] = sw->to;
            }
        }
        o2n_nvn_set_shader_swaps(from, to, n);
    }
    if (gi->shader_depth_off_count) {
        uint64_t keys[O2N_SHADER_DEPTH_OFF_MAX];
        uint32_t n = 0;
        for (uint32_t i = 0; i < gi->shader_depth_off_count; i++) {
            const O2nShaderDepthOff *d = &gi->shader_depth_off[i];
            if (!d->option || o2n_option_on(gi, cfg, d->option - 1u, NULL)) {
                keys[n++] = d->key;
            }
        }
        O2N_INFO("%s: %u of %u pixel shaders (shader_depth_off) are loaded without their "
                 "depth output",
                 O2N_GAME_INFO_NAME, n, gi->shader_depth_off_count);
        o2n_nvn_set_shader_depth_off(keys, n);
    }
    if (gi->timestamps == O2N_TS_RAW) {
        O2N_INFO("%s: GPU counter report timestamps stay in Switch 1 ticks, 614.4 a "
                 "microsecond (gpu_timestamps raw)",
                 O2N_GAME_INFO_NAME);
    }
    if (gi->bisect_n) {
        o2n_nvn_set_bisect(gi->bisect, gi->bisect_n, gi->bisect_ms ? gi->bisect_ms : 2000);
    }
    if (gi->dither == O2N_DITHER_FLAT) {
        O2N_INFO("%s: ordered-dither tables in shader constants are flattened: screen-door "
                 "fades switch at half opacity (gpu_ordered_dither flat)",
                 O2N_GAME_INFO_NAME);
    }
    /* The plain gpu_max_anisotropy line, or the lowest of the lines whose
       option is on. */
    uint32_t aniso = gi->max_aniso;
    const char *aniso_opt = NULL;
    for (uint32_t k = 0; k < gi->option_count; k++) {
        uint32_t v = gi->max_aniso_opt[k];
        if (v && (!aniso || v < aniso) && o2n_option_on(gi, cfg, k, NULL)) {
            aniso = v;
            aniso_opt = gi->option[k].name;
        }
    }
    o2n_nvn_set_max_anisotropy(aniso);
    o2n_nvn_set_lod_bias_aniso(gi->lod_bias_aniso_x100);
    if (gi->lod_bias_aniso_x100) {
        const int32_t mag = gi->lod_bias_aniso_x100 < 0 ? -gi->lod_bias_aniso_x100
                                                        : gi->lod_bias_aniso_x100;
        O2N_INFO("%s: samplers with anisotropic filtering and mip levels get a level of detail "
                 "bias of %s%d.%02d more (gpu_lod_bias_aniso)",
                 O2N_GAME_INFO_NAME, gi->lod_bias_aniso_x100 < 0 ? "-" : "+", mag / 100, mag % 100);
    }
    o2n_nvn_set_sync_cb_fence(gi->sync_cb_fence);
    if (gi->sync_cb_fence != 1) {
        O2N_INFO("%s: sync waits %s (gpu_sync_cb_fence %s)", O2N_GAME_INFO_NAME,
                 gi->sync_cb_fence == 0 ? "are answered from the last fence run even with a command buffer fence "
                                          "of theirs queued"
                                        : "alternate between both ways",
                 gi->sync_cb_fence == 0 ? "off" : "alternate");
    }
    o2n_nvn_set_ubo_snap(gi->ubo_snap);
    if (gi->ubo_snap) {
        static const char *const k_us_what[] = {"", "compared", "put back into the game's buffers",
                                                "bound from the queue's own memory"};
        static const char *const k_us_name[] = {"off", "check", "fix", "redirect"};
        O2N_INFO("%s: uniform buffers copied at their bind and %s at the replay (gpu_ubo_snap %s)", O2N_GAME_INFO_NAME,
                 k_us_what[gi->ubo_snap & 3], k_us_name[gi->ubo_snap & 3]);
    }
    o2n_nvn_set_point_fold(gi->point_fold);
    o2n_nvn_set_dither_skip(gi->dither_skip);
    o2n_nvn_set_vs_probe(gi->vs_probe);
    o2n_nvn_set_fs_split(gi->fs_split);
    o2n_nvn_set_alpha_scissor(gi->alpha_scissor);
    o2n_nvn_set_taau(gi->taau);
    o2n_nvn_set_taau3(gi->taau3);
    o2n_nvn_set_taau3_alias(gi->taau3_alias);
    o2n_nvn_set_taau3_sharp(gi->taau3_sharp);
    o2n_nvn_set_taau3_lock(gi->taau3_lock);
    o2n_nvn_set_cuts(gi->cuts);
    o2n_nvn_set_ilist(gi->ilist);
    o2n_nvn_set_lut_keep(gi->lut_keep);
    o2n_nvn_set_shadow_census(gi->shadow_census);
    o2n_nvn_set_shadow_copy(gi->shadow_copy);
    o2n_nvn_set_tlv_half(gi->tlv_half);
    o2n_nvn_set_cut_outlines(gi->cut_outlines, gi->cut_outlines_small);
    o2n_nvn_set_cond_skip(gi->cond_skip);
    o2n_nvn_set_box_blur(gi->box_blur); /* (sf171) */
    o2n_late_set(gi->tiled_data); /* (sf192) */
    if (gi->tiled_data) {
        O2N_INFO("%s: data a texture is made over are put in order when something first reads them (tiled_data)", O2N_GAME_INFO_NAME);
    }
    o2n_nvn_set_menu_blur(gi->menu_blur); /* (sf187) */
    if (gi->menu_blur) {
        O2N_INFO("%s: the pause menu's blur by tiles: %s (gpu_menu_blur)", O2N_GAME_INFO_NAME,
                 gi->menu_blur == 1u ? "on" : "loaded, off until switched");
    }
    o2n_nvn_set_unseen(gi->unseen); /* (sf265) */
    if (gi->unseen) {
        O2N_INFO("%s: work whose picture nothing shows is left out: %s (gpu_unseen)", O2N_GAME_INFO_NAME,
                 gi->unseen == 1u ? "on" : "loaded, off until switched");
    }
    o2n_nvn_set_ui_even(gi->ui_even); /* (sf279) */
    o2n_nvn_set_fig_even(gi->ui_even ? gi->fig_even : 0u); /* (sf363) */
    if (gi->ui_even) {
        O2N_INFO("%s: the interface at the pace of the made pictures: %s (gpu_ui_even)", O2N_GAME_INFO_NAME, gi->ui_even == 1u ? "on" : "loaded, off until switched");
    }
    o2n_nvn_set_lamp_keep(gi->lamp_keep);
    if (gi->lamp_keep) {
        O2N_INFO("%s: lamps' kept shadow maps are put back where casters drew: %s (gpu_lamp_keep)", O2N_GAME_INFO_NAME,
                 gi->lamp_keep == 1u ? "on" : gi->lamp_keep == 3u ? "on, checked" : "loaded, off until switched");
    }
    o2n_nvn_set_skin_cull(gi->skin_cull); /* (sf296) */
    if (gi->skin_cull) {
        O2N_INFO("%s: draws with bones that lie outside the view are left out: %s (gpu_skin_cull)", O2N_GAME_INFO_NAME, gi->skin_cull == 1u ? "on" : "loaded, off until switched");
    }
    o2n_nvn_set_shader_warm(gi->shader_warm_blank ? 2u : gi->shader_warm); /* (sf323) */
    o2n_nvn_set_lean(gi->lean); /* (sf327) */
    if (gi->lean) {
        O2N_INFO("%s: lean pairs of shaders for the dungeon's fog and dust: %s (gpu_lean)", O2N_GAME_INFO_NAME, gi->lean == 1u ? "on" : "loaded, off until switched");
    }
    o2n_nvn_set_sun_late(gi->sun_late); /* (sf320) */
    if (gi->sun_late) {
        O2N_INFO("%s: leaves go into the sun's map only where its light would show: %s (gpu_sun_late)", O2N_GAME_INFO_NAME, gi->sun_late == 1u ? "on" : "loaded, off until switched");
    }
    o2n_nvn_set_late_prepass(gi->late_prepass); /* (sf316) */
    if (gi->late_prepass) {
        O2N_INFO("%s: prepass draws that left nothing wait for the pass's end: %s (gpu_late_prepass)", O2N_GAME_INFO_NAME, gi->late_prepass == 1u ? "on" : "loaded, off until switched");
    }
    o2n_nvn_set_box_ask(gi->box_ask); /* (sf315) */
    if (gi->box_ask) {
        O2N_INFO("%s: hidden unmoving things are asked for with their boxes: %s (gpu_box_ask)", O2N_GAME_INFO_NAME, gi->box_ask == 1u ? "on" : "loaded, off until switched");
    }
    o2n_nvn_set_volumes(gi->volumes); /* (sf312) */
    if (gi->volumes) {
        O2N_INFO("%s: the light volumes are filled when something reads them: %s (gpu_volumes)", O2N_GAME_INFO_NAME, gi->volumes == 1u ? "on" : gi->volumes == 2u ? "loaded, off until switched" : "counted only");
    }
    o2n_nvn_set_sun_ask(gi->sun_ask); /* (sf311) */
    if (gi->sun_ask) {
        O2N_INFO("%s: the sun's light is drawn where it lights something: %s (gpu_sun_ask)", O2N_GAME_INFO_NAME, gi->sun_ask == 1u ? "on" : gi->sun_ask == 2u ? "loaded, off until switched" : "counted only");
    }
    o2n_nvn_set_fs_mat(gi->fs_mat); /* (sf307) */
    o2n_nvn_set_marks(gi->marks); /* (sf337) */
    if (gi->marks) {
        O2N_INFO("%s: people are not drawn a second time for the outlines: %s (gpu_marks)", O2N_GAME_INFO_NAME, gi->marks == 1u ? "on" : gi->marks == 2u ? "loaded, off until switched" : "counted only");
    }
    o2n_nvn_set_portrait(gi->portrait); /* (sf349) */
    if (gi->portrait) {
        O2N_INFO("%s: talking portraits, their shadows and the banner behind the clock are drawn in pieces, only where they show: %s (gpu_portrait)", O2N_GAME_INFO_NAME, gi->portrait == 1u ? "on" : "loaded, off until switched");
    }
    o2n_nvn_set_lights(gi->lights); /* (sf332) */
    if (gi->lights) {
        O2N_INFO("%s: lamps, sun and sky through short shaders while the frame holds plain surfaces only: %s (gpu_lights)", O2N_GAME_INFO_NAME, gi->lights == 1u ? "on" : "loaded, off until switched");
    }
    o2n_nvn_set_menu_lean(gi->unseen ? gi->menu_lean : 0u); /* (sf528) */
    if (gi->menu_lean) {
        O2N_INFO("%s: the pause menu's pages without what repeats itself and what nobody sees: %s (gpu_menu_lean)", O2N_GAME_INFO_NAME,
                 !gi->unseen ? "off, it needs gpu_unseen" : gi->menu_lean == 1u ? "on" : "loaded, off until switched");
    }
    const bool lj_can = gi->lights && gi->fs_mat && gi->quad_clear; /* (gpu_lamp_join) */
    o2n_nvn_set_lamp_join(lj_can ? gi->lamp_join : 0u);
    if (gi->lamp_join) {
        O2N_INFO("%s: a shadowed lamp's passes in its light's own draw, the lounge's sun for people alone: %s (gpu_lamp_join)", O2N_GAME_INFO_NAME,
                 !lj_can ? "off, it needs gpu_lights, gpu_fs_mat and gpu_quad_clear" : gi->lamp_join == 1u ? "on" : "loaded, off until switched");
    }
    if (gi->fs_mat) {
        O2N_INFO("%s: pixel shaders folded for their materials' constants: %s (gpu_fs_mat)", O2N_GAME_INFO_NAME, gi->fs_mat == 1u ? "on" : "loaded, off until switched");
    }
    o2n_nvn_set_own_compression(gi->own_comp); /* (sf294) */
    if (gi->own_comp) {
        O2N_INFO("%s: the runtime's own pictures are packed by the GPU:%s%s%s%s (gpu_own_compression)", O2N_GAME_INFO_NAME, gi->own_comp & 1u ? " the interface's layers" : "",
                 gi->own_comp & 2u ? " the upscaler's" : "", gi->own_comp & 4u ? " the world behind people" : "", gi->own_comp & 8u ? " the window's" : "");
    }
    o2n_taau3_set_own_lean(gi->own_lean); /* (sf346) */
    if (gi->own_lean) {
        O2N_INFO("%s: the upscaler, the pictures ahead of time and the world behind people through shorter modules: %s (gpu_own_lean)", O2N_GAME_INFO_NAME, gi->own_lean == 1u ? "on" : "loaded, off until switched");
    }
    o2n_taau3_set_plate(gi->plate); /* (sf278) */
    if (gi->plate) {
        O2N_INFO("%s: the world behind people is remembered: %s (gpu_plate)", O2N_GAME_INFO_NAME, gi->plate == 1u ? "on" : "loaded, off until switched");
    }
    if (gi->box_blur) {
        static const char *const k_bb[] = {"off", "on", "loaded, off until switched", "on, as wide as at full resolution"};
        O2N_INFO("%s: the town map's blur in two passes: %s (gpu_box_blur)", O2N_GAME_INFO_NAME, k_bb[gi->box_blur & 3u]);
    }
    o2n_zc_set(gi->zcull_keep); /* (sf180) */
    if (gi->zcull_keep) {
        O2N_INFO("%s: the coarse depth kept across changes of the depth target%s (gpu_zcull_keep)", O2N_GAME_INFO_NAME,
                 gi->zcull_keep == 1 ? ": ready, off until switched" : "");
    }
    o2n_nvn_set_early_z(gi->early_z); /* (sf172) */
    if (gi->early_z) {
        O2N_INFO("%s: the depth test before the pixel shader where it is safe, leaves in two steps%s (gpu_early_z)", O2N_GAME_INFO_NAME,
                 gi->early_z == 2 ? ": loaded, off until switched" : "");
    }
    o2n_nvn_set_lod(gi->lod); /* (sf173) */
    if (gi->lod) {
        O2N_INFO("%s: each mesh with the triangles its size on the screen needs%s (gpu_lod)", O2N_GAME_INFO_NAME,
                 gi->lod == 2 ? ": loaded, off until switched" : "");
    }
    o2n_nvn_set_inst_prefetch(gi->inst_prefetch); /* (sf173) */
    o2n_nvn_set_framegen(gi->framegen); /* (sf163) */
    o2n_nvn_set_framegen_ahead(gi->framegen_ahead); /* (sf275) */
    o2n_nvn_set_framegen_late(gi->framegen_late);   /* (sf352) */
    o2n_nvn_set_framegen_people(gi->framegen_drawn); /* (sf368) */
    o2n_taau3_set_people(gi->framegen_drawn);
    if (gi->framegen) {
        O2N_INFO("%s: a made picture %s: %s (gpu_framegen)", O2N_GAME_INFO_NAME, gi->framegen_drawn ? "of the world ahead of time, people drawn once more between two poses" : gi->framegen_late ? "of the world ahead of time, people between two poses" : gi->framegen_ahead ? "ahead of time, by the next frame's camera" : "between two frames",
                 gi->framegen == 1 ? "on" : "loaded, off until switched");
    }
    o2n_taau3_set_defade(gi->taau3_defade); /* (sf121) */
    if (gi->taau3_defade) {
        O2N_INFO("%s: the fade pattern evened before the upscaler: %s (gpu_taau3_defade)", O2N_GAME_INFO_NAME,
                 gi->taau3_defade == 1   ? "on"
                 : gi->taau3_defade == 3 ? "auto, in frames with a fading draw and the 3 after"
                 : gi->taau3_defade == 4 ? "exact: the fading draws once more without the pattern"
                                         : "loaded, off until switched");
    }
    if (gi->cond_skip) {
        static const char *const k_cs[] = {"off", "on", "alternate", "count"};
        O2N_INFO("%s: G-buffer and velocity draws whose prepass draw passed no sample skipped by the GPU: %s (gpu_cond_skip)",
                 O2N_GAME_INFO_NAME, k_cs[gi->cond_skip & 3u]);
        if (gi->cond_skip >> 4) { /* (twins) */
            O2N_INFO("%s: and G-buffer draws whose prepass draw passed none: %s (gpu_cond_skip ... prepass)", O2N_GAME_INFO_NAME, k_cs[gi->cond_skip >> 4 & 3u]);
        }
    }
    o2n_nvn_set_gpu_bench(gi->gpu_bench);
    o2n_nvn_set_ring_mib(gi->ring_mib);
    o2n_nvn_set_burst(gi->burst); /* P3R fork (sf80) */
    o2n_nvn_set_fs_ubo(gi->fs_ubo); /* P3R fork (sf81) */
    o2n_nvn_set_slist(gi->slist);   /* P3R fork (sf83) */
    o2n_nvn_set_rawcap(gi->rawcap[0], gi->rawcap[1]); /* P3R fork (sf84) */
    o2n_nvn_set_fps_adaptive_down(gi->fps_adaptive_down_us); /* (sf95) */
    o2n_nvn_set_engine_slack(gi->engine_slack_at, gi->engine_slack_us[0], gi->engine_slack_us[1],
                             gi->engine_slack_alt);          /* (sf105) */
    o2n_nvn_set_engine_sync(gi->engine_sync_at);             /* (sf129) */
    o2n_st_set(gi->screen_meter);                            /* (sf192) */
    {
        char dir[O2N_PATH_MAX];
        snprintf(dir, sizeof(dir), "%s/%s", O2N_GAMES_DIR, game);
        o2n_pm_setup(gi->port_menu, dir);                    /* (sf108) */
    }
    o2n_nvn_set_sun_gate(gi->sun_gate);                      /* (sf124) */
    o2n_pm_sun_gate(gi->sun_gate, gi->sun_gate_n, gi->sun_gate_rt, gi->sun_gate_casc, gi->sun_gate_px);
    if (gi->sun_gate) {
        char steps[160];
        uint32_t o = 0;
        for (uint32_t i = 0; i < gi->sun_gate_n && o + 24u < sizeof(steps); i++) {
            const int th = (int)(gi->sun_gate_rt[i] * 1000.0f + 0.5f);
            if (gi->sun_gate_casc[i] > 0) {
                o += (uint32_t)snprintf(steps + o, sizeof(steps) - o, "%s%d.%03d/%d", i ? " " : "", th / 1000, th % 1000,
                                        (int)gi->sun_gate_casc[i]);
            } else {
                o += (uint32_t)snprintf(steps + o, sizeof(steps) - o, "%s%d.%03d", i ? " " : "", th / 1000, th % 1000);
            }
        }
        O2N_INFO("%s: the sun gate: %s, steps %s, lit above %u px (gpu_sun_gate)", O2N_GAME_INFO_NAME,
                 gi->sun_gate == 3 ? "on, sparse while a step holds" : gi->sun_gate == 2 ? "on" : "count only", steps,
                 gi->sun_gate_px);
    }
    o2n_nvn_set_split_idle(gi->split_idle);                  /* (sf96) */
    o2n_nvn_set_equal_bias(gi->equal_bias);                  /* (sf97) */
    o2n_nvn_set_fs_set(gi->fs_set);                          /* (sf98) */
    o2n_nvn_set_present_nearest(gi->present_nearest);        /* (sf102) */
    if (gi->vs_set_given) {
        o2n_nvn_set_vs_set(gi->vs_set);                      /* (sf99) */
    }
    o2n_nvn_set_velocity_bias(gi->velocity_bias, gi->velocity_bias_by[0], gi->velocity_bias_by[1]); /* (sf94) */
    o2n_nvn_set_taau4(gi->taau4);                     /* P3R fork (sf87) */
    o2n_nvn_set_texinit_early(gi->texinit_early);
    o2n_nvn_set_rec_copy(gi->rec_copy);
    o2n_nvn_set_rec_mirror(gi->rec_mirror); /* P3R fork (sf132) */
    o2n_nvn_set_draw_stats(!gi->draw_stats_off); /* P3R fork (sf135) */
    o2n_nvn_set_present_direct(gi->present_direct); /* P3R fork (sf141) */
    o2n_nvn_set_texinit_post(gi->texinit_post);
    o2n_nvn_set_kind_cache(gi->kind_cache_off ? 0u : 1u);
    o2n_nvn_set_overlap_census(gi->overlap_census);
    for (uint32_t i = 0; i < gi->cvar_alt_count; i++) {
        /* P3R fork: cvar_alt. The word's runtime address: the module's place in the arena plus the offset, inside
           the module's image (BSS included). */
        const O2nCvarAlt *c = &gi->cvar_alt[i];
        uint64_t addr = 0;
        for (uint32_t m = 0; m < g_b.lay.count; m++) {
            const O2nModuleLayout *ml = &g_b.lay.mod[m];
            if (strcmp(ml->name, c->module) == 0 && (uint64_t)c->offset + 4u <= ml->size) {
                addr = g_b.dst + ml->offset + c->offset;
            }
        }
        if (!addr) {
            FAIL("%s: cvar_alt %s+0x%x: the game has no module %s, or the offset is past its image",
                 O2N_GAME_INFO_NAME, c->module, c->offset, c->module);
        }
        o2n_nvn_cvar_alt_add(addr, c->module, c->offset, c->is_float, c->a, c->b);
    }
    if (gi->texture_pool_at[0]) { /* (sf180) */
        uint64_t at[3] = {0, 0, 0};
        for (uint32_t m = 0; m < g_b.lay.count; m++) {
            const O2nModuleLayout *ml = &g_b.lay.mod[m];
            for (uint32_t k = 0; k < 3 && strcmp(ml->name, "main") == 0; k++) {
                at[k] = gi->texture_pool_at[k] + 0x30u <= ml->size ? g_b.dst + ml->offset + gi->texture_pool_at[k] : 0;
            }
        }
        if (!at[0] || !at[1] || !at[2]) {
            FAIL("%s: texture_pool: an offset lies past main's image", O2N_GAME_INFO_NAME);
        }
        o2n_texpool_setup(at[0], at[1], at[2], gi->texture_pool_mb[0], gi->texture_pool_mb[1], gi->texture_pool_mb[2]);
        if (gi->texture_boost_at) { /* (sf527) as far from the pool's as in the file */
            o2n_texpool_boost(at[0] - gi->texture_pool_at[0] + gi->texture_boost_at, gi->texture_boost_pct);
        }
        if (gi->fast_loads_at[0]) { /* (sf540) */
            const uint64_t base = at[0] - gi->texture_pool_at[0];
            const uint32_t is = o2n_lf_setup(base + gi->fast_loads_at[0], base + gi->fast_loads_at[1]);
            if (is == 1u) {
                O2N_INFO("loads: behind a filled screen no world, no waiting for the beat, the engine's limits lifted, the console's fast mode (fast_loads)");
            } else {
                O2N_ERR("fast_loads: main+0x%lx or +0x%lx is not what it should be, or the game cannot be asked for its fades (%u); loads take as long as ever", (unsigned long)gi->fast_loads_at[0], (unsigned long)gi->fast_loads_at[1], is);
            }
        }
    }
    o2n_nvn_set_vtg_test(gi->vtg_test[0], gi->vtg_test[1]);
    if (gi->vs_probe) {
        O2N_INFO("%s: draws without a pixel shader (gpu_dither_skip) through a vertex shader of shaders.vsprobe go "
                 "through its variants (gpu_vs_probe %s)", O2N_GAME_INFO_NAME, gi->vs_probe == 1 ? "on" : "alternate");
    }
    if (gi->dither_skip) {
        O2N_INFO("%s: depth-only draws through a dither fade pixel shader that cannot discard go out with no pixel "
                 "shader, draws through one that only discards are skipped (gpu_dither_skip %s)",
                 O2N_GAME_INFO_NAME, gi->dither_skip == 1 ? "on" : "alternate");
    }
    if (gi->point_fold) {
        O2N_INFO("%s: draws through one-pass point light shadow geometry shaders with a folded vertex shader go "
                 "out once per cube face with no geometry stage, once the GPU test shows the layer register at "
                 "work (gpu_point_fold %s)",
                 O2N_GAME_INFO_NAME, gi->point_fold == 1 ? "on" : "alternate");
    }
    g_o2n_gfx.fps_low = gi->fps_adaptive;
    o2n_nvn_set_fps_adaptive_up(gi->fps_adaptive_up); /* P3R fork (sf73) */
    o2n_nvn_set_fps_adaptive_up_frames(gi->fps_adaptive_up_frames); /* P3R fork (sf86) */
    o2n_nvn_set_fps_adaptive_alt(gi->fps_adaptive_alt ? gi->fps_adaptive : 0);
    if (gi->fps_adaptive) {
        O2N_INFO("%s: presents drop to %u a second while frames miss fps_limit, and go back once they fit "
                 "(fps_adaptive)",
                 O2N_GAME_INFO_NAME, gi->fps_adaptive);
    }
    o2n_nvn_set_quad_clear(gi->quad_clear);
    if (gi->quad_clear) {
        O2N_INFO("%s: one-colour quads over whole targets (FDefaultPS) become colour clears: %s "
                 "(gpu_quad_clear)",
                 O2N_GAME_INFO_NAME, gi->quad_clear == 1 ? "on" : "alternate");
    }
    o2n_nvn_set_service_core3(gi->service_core3 ? gi->service_core3 - 1 : O2N_SVC_CORE3_ON);
    o2n_nvn_set_service_core3_priority(gi->service_core3_priority);
    if (gi->service_core3) {
        O2N_INFO("%s: the graphics service thread on core 3 (when the process may use it): %s (service_core3)",
                 O2N_GAME_INFO_NAME,
                 gi->service_core3 - 1 == O2N_SVC_CORE3_OFF ? "off" : gi->service_core3 - 1 == O2N_SVC_CORE3_ON ? "on" : "alternate");
    }
    if (gi->game_core3) {
        u64 pmask = 0;
        if (R_SUCCEEDED(svcGetInfo(&pmask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0)) && (pmask & 0x8u)) {
            o2n_gate_set_cores(0xFULL);
            o2n_gate_set_core3_min_prio(gi->game_core3_min_prio);
            if (gi->game_core3_min_prio) {
                O2N_INFO("%s: the game's threads of priority %d and lower run on cores 0-3, the others on 0-2 (game_core3 "
                         "workers)",
                         O2N_GAME_INFO_NAME, (int)gi->game_core3_min_prio);
            } else {
                O2N_INFO("%s: the game's threads run on cores 0-3 (game_core3)", O2N_GAME_INFO_NAME);
            }
        } else {
            O2N_INFO("%s: game_core3 asks for core 3, but the process may not use it (core mask 0x%lx; "
                     "its NPDM needs highest_cpu_id 3): cores 0-2",
                     O2N_GAME_INFO_NAME, (unsigned long)pmask);
        }
    }
    o2n_nvn_set_texture_size(cfg->texture_size);
    if (cfg->texture_size) {
        O2N_INFO("settings: textures with mip levels are drawn at most %u pixels on a side "
                 "(texture_size); the memory of their larger levels is given back",
                 cfg->texture_size);
    }
    if (aniso) {
        O2N_INFO("%s: samplers get at most %ux anisotropic filtering (gpu_max_anisotropy%s%s)",
                 O2N_GAME_INFO_NAME, aniso, aniso_opt ? ", option " : "",
                 aniso_opt ? aniso_opt : "");
    }
    if (gi->barrier_l2 != O2N_BARRIER_L2_OFF) {
        O2N_INFO("%s: game barriers that invalidate texture or shader caches also flush the "
                 "GPU's L2 cache%s (gpu_barrier_l2 %s)",
                 O2N_GAME_INFO_NAME,
                 gi->barrier_l2 == O2N_BARRIER_L2_ON ? "" : ", in turns (alternate)",
                 gi->barrier_l2 == O2N_BARRIER_L2_ON ? "on" : "alternate");
    }
    if (gi->nvn_discard_pool) {
        O2N_INFO("%s: NVN pool %u discards textures that are not render targets (a diagnostic: "
                 "they are not drawn; nvn_discard_pool)",
                 O2N_GAME_INFO_NAME, gi->nvn_discard_pool);
    }
    if (gi->stall_sample_s[0]) {
        O2N_INFO("%s: stall samples %u s and %u s after the first frame (stall_samples)",
                 O2N_GAME_INFO_NAME, gi->stall_sample_s[0], gi->stall_sample_s[1]);
    }
    memcpy(g_o2n_gate.svc_allowed, np->syscalls, sizeof(np->syscalls));
    g_o2n_gate.scale_ticks = np->switch2;
    g_o2n_gate.main_core = np->main_core >= 3 ? np->main_core % 3 : np->main_core;
    g_o2n_gate.main_prio = np->main_priority;
    for (uint32_t m = 0; m < g_b.lay.count && m < O2N_GATE_MAX_MODULES; m++) {
        O2nGateModule *gm = &g_o2n_gate.modules[g_o2n_gate.module_count++];
        o2n_strlcpy(gm->name, g_b.lay.mod[m].name, sizeof(gm->name));
        gm->start = g_b.dst + g_b.lay.mod[m].offset;
        gm->end = gm->start + g_b.lay.mod[m].size;
    }
    g_o2n_gate.modules_start = g_b.dst;
    g_o2n_gate.modules_end = g_b.dst + g_b.lay.patch_offset;
    O2nGateModule *hid = g_o2n_gate.hidden;
    o2n_strlcpy(hid[0].name, "o2n", sizeof(hid[0].name));
    hid[0].start = g_o2n_self_start;
    hid[0].end = g_o2n_self_end;
    o2n_strlcpy(hid[1].name, "patch", sizeof(hid[1].name));
    hid[1].start = g_b.dst + g_b.lay.patch_offset;
    hid[1].end = hid[1].start + g_b.lay.patch_size;
    o2n_strlcpy(hid[2].name, "o2n-heap", sizeof(hid[2].name));
    hid[2].start = o2n_heap_base();
    hid[2].end = hid[2].start + O2N_LAUNCHER_HEAP + g_b.extra;
    g_o2n_gate.hidden_count = 3;
    g_o2n_gate.cave_start = g_b.cave;
    g_o2n_gate.cave_end = g_b.cave + g_b.cave_size;
    g_o2n_gate.heap_base = o2n_heap_base();
    g_o2n_gate.heap_reserve = O2N_LAUNCHER_HEAP + g_b.extra;
    g_o2n_gate.svc_trace = cfg->svc_trace;
    g_o2n_gate.ipc_trace = cfg->ipc_trace;
    g_o2n_gate.retry_stop = cfg->retry_stop;
    O2N_INFO("game stack at 0x%lx, game heap starts 0x%lx into the heap", (unsigned long)
             g_b.stack_dst, (unsigned long)g_o2n_gate.heap_reserve);
    log_memory("after map");
    log_heap_layout(g_o2n_gate.heap_reserve);
    o2n_logfile_pump();

    if (cfg->boot_stop == O2N_STOP_MAP) {
        O2N_INFO("boot_stop = map: everything mapped; undoing");
        cleanup();
        log_memory("after unmap");
        o2n_summary_write("Map test passed (boot_stop = map).");
        o2n_logfile_close();
        return 0;
    }

    /* The game's RomFS, from the dump on the SD card (fsp-srv 200). */
    const char *hide[O2N_ROMFS_HIDE_MAX];
    for (uint32_t i = 0; i < gi->romfs_hide_count; i++) {
        hide[i] = gi->romfs_hide[i];
    }
    if (o2n_title()) {
        o2n_strlcpy(g_b.dump.romfs, o2n_title_loose() ? o2n_title_loose() : O2N_TITLE_GAME, sizeof(g_b.dump.romfs));
    }
    if (o2n_title()) { /* (7.32) */
        char dir[O2N_PATH_MAX];
        snprintf(dir, sizeof(dir), "%s/%s", O2N_GAMES_DIR, game);
        (void)o2n_objects_read(dir); /* (7.32) */
    }
    const bool romfs = o2n_romfs_start(g_b.dump.romfs, hide, gi->romfs_hide_count);
    if (romfs && o2n_romfs_io_find("xrd777/Content/Paks/pakchunk0-SageB.utoc") >= 0) { /* (7.32) the builder has packed the game's newer archives anew: without the Switch 2's shader code in them */
        char dir[O2N_PATH_MAX];
        snprintf(dir, sizeof(dir), "%s/%s", O2N_GAMES_DIR, game);
        if (!o2n_stubs_on()) {
            FAIL("the game's files are packed by a newer builder than this port's: install the port out of the same build (%s)", O2N_STUB_FILE);
        }
        if (!o2n_puts_read(o2n_nvn_game_dir()) && !o2n_puts_read(dir)) {
            O2N_ERR("puts: there is no sound %s: the game's packages stay as they are", O2N_PUTS_FILE);
        }
        O2N_INFO("romfs: the game's newer archives are packed anew (%u choices of changes)", o2n_puts_sets());
    }
    if (o2n_title()) { /* (7.32) */
        char dir[O2N_PATH_MAX];
        snprintf(dir, sizeof(dir), "%s/%s", O2N_GAMES_DIR, game);
        o2n_tint_start(dir);
    }
    if (o2n_title() && g_b.sounds) { /* (7.32) */
        char dir[O2N_PATH_MAX];
        snprintf(dir, sizeof(dir), "%s/%s", O2N_GAMES_DIR, game);
        o2n_sounds_start(dir);
    }
    if (romfs) {
        /* Ranges of RomFS files served from movies.pack (o2n/romfs.h). */
        char ovl[O2N_PATH_MAX];
        if (snprintf(ovl, sizeof(ovl), "%s/%s", o2n_nvn_game_dir(), O2N_ROVL_NAME) <
            (int)sizeof(ovl)) {
            o2n_romfs_overlay_start(0, ovl);
        }
        /* P3R fork (sf108): the port menu's other whole packs (NPCs). */
        for (uint32_t k = 1; k < O2N_ROVL_SETS; k++) {
            if (snprintf(ovl, sizeof(ovl), "%s/movies%u.pack", o2n_nvn_game_dir(), k) < (int)sizeof(ovl)) {
                o2n_romfs_overlay_start(k, ovl);
            }
        }
    }
    o2n_logfile_pump();

    /* Lazy memory for the game's heap (o2n/commit.h). */
    if (gi->mem_bad_line) {
        O2N_ERR("game.ini line %u: invalid memory setting; the default is used",
                gi->mem_bad_line);
    }
    if (gi->memory == O2N_MEMORY_LAZY) {
        g_o2n_gate.lazy_report_real = gi->lazy_report_real;
        if (gi->lazy_report_real) {
            O2N_INFO("lazy memory: the game is told the kernel's memory totals (lazy_report real)");
        }
        uint32_t shift = 10;
        while ((1u << (shift - 10)) < gi->lazy_chunk_kib) {
            shift++;
        }
        if (!o2n_commit_start((uint64_t)gi->lazy_heap_mib << 20, shift)) {
            O2N_ERR("lazy memory is not available; the game gets the real heap");
        } else {
            o2n_reclaim_own();
        }
    } else {
        O2N_INFO("memory = real: the game gets the real heap");
    }
    o2n_logfile_pump();

    /* 6. Enter. */
    int prio = np->main_priority;
    int core = g_o2n_gate.main_core;
    Handle th;
    g_game_boot.entry = g_b.dst + g_b.lay.mod[0].offset;
    rc = svcCreateThread(&th, (void *)(uintptr_t)&o2n_game_entry, &g_game_boot,
                         (void *)(uintptr_t)(g_b.stack_dst + g_b.stack_size), prio, core);
    if (R_FAILED(rc)) {
        FAIL("create game main thread (prio %d core %d): 0x%x", prio, core, rc);
    }
    g_game_boot.thread_handle = th;
    u64 game_tid = 0;
    svcGetThreadId(&game_tid, th);
    o2n_stall_set_main(game_tid);
    O2N_INFO("entering %s at 0x%lx (thread handle 0x%x, id %lu, prio %d, core %d), uptime %lu "
             "ms",
             g_b.lay.mod[0].name, (unsigned long)g_game_boot.entry, th, (unsigned long)game_tid,
             prio, core, (unsigned long)(armTicksToNs(armGetSystemTick()) / 1000000ULL));
    o2n_summary_write("Game entered but the runtime did not write a final report "
                      "(hang, or the app was closed). See last.log.");
    o2n_logfile_pump();
    o2n_logfile_set_mirror(NULL);
    if (hooks && hooks->release_display) {
        hooks->release_display();
    }
    /* Graphics: needs the applet (resource user ID) and sm, so before both
       close. After the boot console is gone, because it shares the window. */
    g_o2n_gfx.overlay = cfg->overlay;
    g_o2n_gfx.fps_limit = cfg->fps_limit;
    g_o2n_gfx.docked_output = cfg->docked_output;
    g_o2n_gfx.upscale = o2n_present_upscale(gi, cfg);
    if (g_o2n_gfx.upscale) {
        O2N_INFO("present: %s for pictures smaller than the screen (the runtime's upscaler; "
                 "the 2D engine's stretch if its self-check fails)",
                 o2n_up_label(g_o2n_gfx.upscale));
    }
    g_o2n_gfx.scene_upscale = o2n_scene_upscale(gi, cfg);
    if (g_o2n_gfx.scene_upscale) {
        O2N_INFO("present: %s in place of the game's stretch of its scene to the picture "
                 "(the game's own stretch if the upscaler's self-check fails)",
                 o2n_up_label(g_o2n_gfx.scene_upscale));
    } else if (gi->scene_upscale && !gi->upscale_group[0]) {
        O2N_ERR("game.ini: scene_upscale without an upscale group: it does nothing");
    }
    g_o2n_gfx.scene_fxaa = o2n_scene_fxaa(gi, cfg);
    if (g_o2n_gfx.scene_fxaa) {
        O2N_INFO("present: the runtime's FXAA on the scene before its upscale, in the DLSS "
                 "stand-in or in place of the game's stretch (scene_fxaa%s%s; none if the FXAA "
                 "check fails)",
                 gi->scene_fxaa_opt ? ", option " : "",
                 gi->scene_fxaa_opt ? gi->option[gi->scene_fxaa_opt - 1].name : "");
    }
    g_o2n_gfx.diagnostics = cfg->diagnostics;
    g_o2n_svc_threads = cfg->diagnostics; /* P3R fork: the per-thread SVC tables (gate.c) cost every SVC a little */
    g_o2n_gfx.draw_timing = cfg->draw_timing;
    g_o2n_gfx.draw_dump_sticks = cfg->draw_dump_sticks;
    g_o2n_save_commit_off = cfg->save_commit_off || cfg->save_dir[0]; /* the card's file system needs no commits */
    g_o2n_gfx.record_buf = g_b.record;
    if (o2n_gfx_service_start()) {
        o2n_logfile_pump();
        o2n_nvn_selftest();
        o2n_logfile_pump();
    }
    /* The game opens appletOE itself. While the runtime's libnx applet was
       open, the game's request failed with sm OutOfSessions (hardware runs
       3-5). With ours closed first, the probe below and the game got a
       session at once (run 6).
       For an NSO libnx defers closing the applet to process exit; mode 2
       closes it now. leave() opens it again to exit through am. */
    boot_wd_start();
    boot_step("SaltyNX and the clocks");
    o2n_saltynx_find();
    handheld_clocks(gi);   /* needs sm, which closes below */
    o2n_nvn_clocks_open(); /* needs sm, which closes below */
    boot_step("save backup and import");
    if (o2n_nvn_write_dir() && o2n_nvn_write_dir()[0]) { /* (sf581) */
        o2n_saves_setup(o2n_nvn_write_dir(), cfg->save_dir[0] ? cfg->save_dir : NULL);
    }
    save_transfer(cfg);    /* needs sm (acc:u0), which closes below */
    boot_step("closing the launcher's applet");
    __nx_applet_exit_mode = 2;
    appletExit();
    O2N_INFO("the launcher's applet is closed");
    boot_step("waiting for a free appletOE session");
    probe_applet_free();
    boot_step("closing sm");
    /* The game connects to sm: itself, and the application's single session
       slot must be free for that. The launcher needs no new service from
       here on. */
    smExit();
    boot_step("the limits at game entry");
    log_limits("at game entry");
    {
        u64 hr = 0;
        svcGetInfo(&hr, InfoType_HeapRegionAddress, CUR_PROCESS_HANDLE, 0);
        O2N_INFO("heap region start at game entry: 0x%lx (launcher base 0x%lx)",
                 (unsigned long)hr, (unsigned long)o2n_heap_base());
    }
    boot_step("starting the game thread");
    o2n_gate_note_thread(th);
    o2n_stall_arm();
    rc = svcStartThread(th);
    boot_wd_stop();
    if (R_FAILED(rc)) {
        O2N_ERR("start game main thread: 0x%x", rc);
        o2n_summary_write("Could not start the game thread; see last.log.");
        leave();
    }
    supervise(th);
    return 0; /* not reached */

fail: {
    char summary[300];
    snprintf(summary, sizeof(summary), "Boot failed: %s", err);
    cleanup();
    o2n_summary_write(summary);
    o2n_logfile_close();
    return -1;
}
}

void o2n_on_launcher_crash(void)
{
    o2n_summary_write("The Ounce2NX runtime itself crashed; see last.log.");
    o2n_logfile_close();
}
