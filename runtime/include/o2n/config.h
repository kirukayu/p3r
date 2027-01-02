#pragma once

/*
 * Per-game files under sdmc:/switch/ounce2nx/games/<folder>/:
 *   game.ini      which installed title boots this folder (written by
 *                 scripts/sdftp.py push-game from the private game profile)
 *   settings.ini  the game's settings (edited with the settings app)
 *
 * Only settings that change behaviour today exist here. Every field has a line
 * in config/settings.ini.example.
 */

#include <stdbool.h>
#include <stdint.h>

#include "o2n/addons.h" /* (sf364) O2nAddon */

#include "o2n/patch.h"
#include "o2n/peek.h"
#include "o2n/pgate.h"

#define O2N_PATH_MAX 512
#define O2N_NAME_MAX 128
/* romfs_hide lines in game.ini: how many, and the longest path (bytes with
   the terminator). */
#define O2N_ROMFS_HIDE_MAX 16
#define O2N_GAME_LOG_MAX 4
#define O2N_PROBE_MAX 8
/* P3R fork (sf124): gpu_sun_gate_steps' steps at most. */
#define O2N_SUN_GATE_STEPS 6
/* Probe veneers: the probes, the present gate (present_gate), the scene
   GPU time (scene_gpu_time) and the frame steps (frame_steps). */
#define O2N_PROBE_SLOTS (O2N_PROBE_MAX + 3)
/* Option sets (game.ini "option" lines): how many, and the longest name and
   label (bytes with the terminator). */
#define O2N_OPTION_MAX 48
#define O2N_OPTION_NAME_MAX 16
#define O2N_OPTION_LABEL_MAX 64
#define O2N_OPTION_NOTE_MAX 96
#define O2N_ROMFS_HIDE_LEN 160

#define O2N_SD_ROOT "sdmc:/switch/ounce2nx"
#define O2N_GAMES_DIR O2N_SD_ROOT "/games"
/* Shared logs: a title that did not find its folder, and titles built
   before each game had its own (O2N_GAME_LOG_DIR). */
#define O2N_LOG_DIR O2N_SD_ROOT "/logs"
/* In a game's folder: its logs and captures (o2n_log_dir). */
#define O2N_GAME_LOG_DIR "logs"
/* In a game's folder: starts the draw dump when present ("after M frames
   N", nvn_dk.c). */
#define O2N_DRAWDUMP_NAME "drawdump.txt"
/* In a game's folder: each module the game loads with nn::ro, kept once as
   <build ID>.nro for the PC shader extractor (src/runtime/ro.c,
   scripts/sdftp.py pull-modules). */
#define O2N_MODULE_DIR "modules"
/* Compute shader tests run by the NVN self-test when present (nvn_cstest.c). */
#define O2N_CSTEST_DIR O2N_SD_ROOT "/cstest"
/* The draw dump request of titles built before O2N_DRAWDUMP_NAME, still
   read when the game's folder has none. */
#define O2N_DRAWDUMP_FILE O2N_SD_ROOT "/drawdump.txt"
#define O2N_SETTINGS_NAME "settings.ini"
#define O2N_GAME_INFO_NAME "game.ini"
/* In a game's folder: the shaders earlier runs loaded (nvn_dk.c). */
#define O2N_WARM_NAME "shaders-warm.txt"

#define O2N_CONFIG_VERSION 3
/* retry_stop: consecutive failures of one IPC command after which the game
   is stopped; the default is 0, off (set up for playing). */
#define O2N_RETRY_STOP_DEFAULT 0
#define O2N_RETRY_STOP_MAX 100000
/* fps_limit: presents a second, 0 (off) or O2N_FPS_LIMIT_MIN..MAX. */
#define O2N_FPS_LIMIT_MIN 20u
#define O2N_FPS_LIMIT_MAX 60u
/* texture_size: the longest side, in pixels, a texture is drawn at; 0
   (full) or one of these. Larger textures with a mip chain are drawn from
   their first level that fits, and the memory of the levels above it is
   given back (nvn.c tex_cut). */
#define O2N_TEXTURE_SIZE_COUNT 5u
extern const uint32_t o2n_texture_sizes[O2N_TEXTURE_SIZE_COUNT]; /* 2048, 1024, 512, 256, 128 */
/* The recording buffer an application hands am (libnx, switchbrew: 0x6000000). */
#define O2N_VIDEO_CAPTURE_BYTES 0x6000000ull

typedef enum {
    O2N_TRACE_OFF = 0,   /* nothing per call */
    O2N_TRACE_FIRST = 1, /* the first few calls of each kind, then a count */
    O2N_TRACE_ALL = 2,   /* every call (slow, large logs) */
} O2nTraceMode;

typedef enum {
    O2N_STOP_SELFTEST = 0, /* run the self-test only */
    O2N_STOP_MAP = 1,      /* load, rewrite and map the game, then unmap */
    O2N_STOP_RUN = 2,      /* enter the game */
} O2nBootStop;

typedef struct {
    int version;
    int log_level;        /* O2nLogLevel */
    O2nTraceMode svc_trace;
    O2nTraceMode ipc_trace;
    O2nBootStop boot_stop;
    uint32_t retry_stop;  /* 0 = never stop a retry loop */
    bool overlay;         /* status strip over the game's picture (frames, activity, log) */
    /* Video recording (holding Capture): the runtime gives am
       O2N_VIDEO_CAPTURE_BYTES of transfer memory at boot. Needs the title's
       NACP VideoCapture = 1, which pack-game writes. */
    bool video_capture;
    uint32_t fps_limit;   /* presents a second at most; 0 = the game's own pace */
    /* The render resolution (render = <w>x<h>), in both modes: one of the
       game's render sizes (o2n_render_sizes); another value means the
       largest offered size not above it. Default 1280x720, or the
       profile's (O2nGameInfo render_w/h). render_set: it came from the file
       (or the settings app); until then o2n_config_game_defaults takes the
       profile's. */
    uint16_t render_w, render_h;
    bool render_set;
    /* upscaling = none|<value>: the member "<group>:<value>" of the game's
       upscale group, which upscales the scene to O2N_OUTPUT_WIDTH x HEIGHT;
       empty (none): the picture is the render size, stretched to the
       screen by the runtime. A value the game does not declare is none. */
    char upscaling[O2N_OPTION_NAME_MAX];
    /* upscaling came from the file (or the settings app); until then
       o2n_config_game_defaults takes the profile's default member. */
    bool upscaling_set;
    /* dynamic = on|off: lower the scene, as far as the floor
       (dynamic_floor = <w>x<h>, a render size below the render resolution),
       to hold the fps limit. Default on, floor 640x360, or the profile's
       floor (O2nGameInfo floor_w/h). floor_set: the floor came from the file
       (or the settings app); until then o2n_config_game_defaults takes the
       profile's. */
    bool dynamic;
    uint16_t floor_w, floor_h;
    bool floor_set;
    /* texture_size = full|2048|1024|512: the largest texture side drawn
       (0: full detail). texture_size_set: it came from the file (or the
       settings app); until then o2n_config_game_defaults takes the
       profile's (O2nGameInfo texture_size). */
    uint32_t texture_size;
    bool texture_size_set;
    /* The picture sent when docked: 720 (the default; the console scales
       1280x720 to the TV) or 1080 (the runtime stretches it to
       O2N_OUTPUT_DOCKED_WIDTH x HEIGHT). Handheld is always 1280x720. Not
       in the settings app. */
    uint32_t docked_output;
    /* The rendering diagnostics: pass summaries, command captures, pass
       readback (rb-N.bin) and screen dumps (screen-N.bmp) on fixed and
       periodic frames. Each one stops the game for seconds while the files
       are written, so they are off unless turned on. */
    bool diagnostics;
    /* GPU time by draw: one frame in a few is timed draw by draw for the
       frame pacing summary (o2n/passtime.h). Those frames run slower, so it
       is off unless turned on. */
    bool draw_timing;
    /* Both sticks pressed in at once start a draw dump of 2 frames (nvn_dk.c,
       "on sticks frames N"; once per start). Off unless turned on. */
    bool draw_dump_sticks;
    /* P3R fork: save_commit = off (test runs): the game's save data commits
       (IFileSystem Commit on its fsp-srv session) are answered by the runtime
       with success and never reach fs, so nothing a test does is kept in the
       player's saves. On unless turned off. */
    bool save_commit_off;
    /* P3R fork (sf170): save_dir = <name> (test runs; letters, digits, - and _): the account save is the folder <game>/<name>/ of the
       card, made from a copy of the player's save when it is not there yet. The game never opens the player's save, and what a
       test saves is there the next time. */
    char save_dir[32];
    /* The player's choice for the game's option sets (O2nGameInfo option),
       by name: "option = <name> on|off" lines. An option without a line
       here takes its default from game.ini. */
    char option_name[O2N_OPTION_MAX][O2N_OPTION_NAME_MAX];
    bool option_on[O2N_OPTION_MAX];
    uint32_t option_count;
} O2nConfig;

void o2n_config_defaults(O2nConfig *cfg);
/* Missing file: defaults, returns true. Unknown keys are ignored. */
bool o2n_config_load(O2nConfig *cfg, const char *path);
bool o2n_config_save(const O2nConfig *cfg, const char *path);
/* Sets the player's choice for option `name` (adds it if new; false when the
   table is full or the name is invalid). */
bool o2n_config_set_option(O2nConfig *cfg, const char *name, bool on);

typedef enum {
    O2N_MEMORY_LAZY = 0, /* heap mapped on first touch (o2n/commit.h); default */
    O2N_MEMORY_REAL = 1, /* the game gets real heap memory, as much as is free */
} O2nMemoryMode;

/* handheld_clocks (game.ini, from the game's local.ini): the apm performance
   configuration the runtime asks for in handheld mode (boot.c). */
typedef enum {
    O2N_CLOCKS_RETAIL = 0,  /* 0x92220008: CPU 1020, GPU 460.8, memory 1331.2 MHz */
    O2N_CLOCKS_MEMORY_1600, /* 0x92220007: the same with memory at 1600 MHz */
    O2N_CLOCKS_SYSTEM,      /* no request: the system's own (GPU 307.2 MHz) */
} O2nHandheldClocks;

/* Lazy memory defaults. The heap size is a runtime choice: the reference
   emulator notes Switch 2 titles getting about 9.5 GiB of heap (unverified
   on hardware). */
#define O2N_LAZY_HEAP_MIB_DEFAULT 9728u
#define O2N_LAZY_HEAP_MIB_MIN 512u
#define O2N_LAZY_HEAP_MIB_MAX 30720u
#define O2N_LAZY_CHUNK_KIB_DEFAULT 64u

/* A named option set from game.ini:
     option = <name> on|off <label>
   <name>: letters, digits and '_', at most O2N_OPTION_NAME_MAX - 1 bytes;
   on|off: the default; <label>: what the settings app shows. Patch lines
   "patch = @<name> ..." after it belong to the set and apply only when it is
   on (o2n/patch.h). The game's code changes are per game (the profile); the
   mechanism is not.
   A name "<group>:<value>" makes the set one choice of a group, such as
   render sizes: at most one member is on (none: the game's own code), at
   most one is on by default, and the settings app shows the group as one
   row. */
typedef struct {
    char name[O2N_OPTION_NAME_MAX];
    char label[O2N_OPTION_LABEL_MAX];
    bool default_on;
    /* note = <name> <text>: what the settings app says under the row while
       this choice is on (an option without a size). Empty without one. */
    char note[O2N_OPTION_NOTE_MAX];
} O2nOption;

/* Scene size (game.ini "size_step" and "scene_size" lines): the game's own
   sites take words built from the player's render settings (O2nConfig
   render_w/h, upscaling, dynamic, floor_w/h; o2n_scene_choice):
     size_step = <width>x<height>
     scene_size = <module>+0x<offset> 0x<old word> 0x<new word> <value> [note]
   The picture (the game's window size, its UI and the size its buffers are
   made for) is O2N_OUTPUT_WIDTH x HEIGHT with an upscaler, else the render
   size; the scene is drawn at the render size and upscaled to the picture.
   <value> is fixed (the new word as written), or handheld.w, handheld.h,
   docked.w, docked.h: the picture's width or height (both modes take the
   same picture). A new word that is a movz gets that size as its 16-bit
   immediate; with a trailing f (handheld.wf, docked.hf, ...) the immediate
   becomes the top half of the size as a float, which must be exact. A new
   word of 0 is a data word (a size table entry): the word becomes the size,
   or its float bits with f. A value can end with -<rank>/<ranks> (rank 0 to
   ranks, ranks 1 to O2N_SCENE_RANK_MAX): it starts at the render size, and
   with dynamic resolution lies rank/ranks of the way down to the floor, in
   whole size steps. Dynamic resolution aims for the fps limit (O2nConfig
   fps_limit): without a limit, or without a floor below the render size,
   every rank is the render size. <value> dyn is the new word as written and
   fps (fpsf) the limit as a movz immediate or data word (as a float);
   floor.lo and floor.hi the low and high 16 bits of the floor over the
   picture as a float (the floor width / the picture width), as the
   immediate of a movz or movk at shift 0 (lo) or 16 (hi). These apply only
   with dynamic resolution, else the game's word stays. live.lo and
   live.hi (data words, always written) are the low and high 32 bits of the
   address of the runtime's live scene size (o2n/livesize.h): 8 bytes, the
   width in the low 32 bits and the height in the high, the render size
   that dynamic resolution moves toward the floor from frame to frame. The
   render sizes below 1280x720 need size_step: each lies a whole number of
   steps below 1280x720, the same number across and down. The old
   "size = ..." lines are refused (size_old_line). */
#define O2N_SCENE_SITE_MAX 128
/* The words boot checks and applies: the profile's patches and its scene
   size words, each up to its own limit. */
#define O2N_PATCH_USE_MAX (O2N_PATCH_MAX + O2N_SCENE_SITE_MAX)
/* The picture the runtime presents in handheld mode (the screen), and also
   when docked with docked_output = 720 (the default). The boot layer's
   framebuffers have this size, and it is the largest render size. */
#define O2N_OUTPUT_WIDTH 1280u
#define O2N_OUTPUT_HEIGHT 720u
/* The picture when docked with docked_output = 1080. */
#define O2N_OUTPUT_DOCKED_WIDTH 1920u
#define O2N_OUTPUT_DOCKED_HEIGHT 1080u
#define O2N_SCENE_RANK_MAX 32
enum {
    O2N_SCENE_FIXED = 0,
    O2N_SCENE_HANDHELD = 1,
    O2N_SCENE_DOCKED = 2,
    O2N_SCENE_DYN = 3, /* the word as written, only with dynamic resolution */
    O2N_SCENE_FPS = 4, /* the fps limit, only with dynamic resolution */
    O2N_SCENE_FLOOR = 5, /* the floor over the render size as a float (half: 0 its
                            low 16 bits, 1 its high), only with dynamic resolution */
    O2N_SCENE_LIVE = 6,  /* the address of the live scene size (half: 0 its low 32
                            bits, 1 its high), a data word, always */
};
typedef struct {
    O2nPatch site;    /* new_word: the word, the movz to fill in, or 0: a data word */
    uint8_t mode;     /* O2N_SCENE_* */
    uint8_t height;   /* 0 width, 1 height */
    uint8_t as_float; /* the immediate (or data word) is the size as a float */
    uint8_t rank;     /* steps of ranks toward the floor; 0 of 0: the size */
    uint8_t ranks;
    uint8_t half;     /* O2N_SCENE_FLOOR: 0 the float's low 16 bits, 1 the high;
                         O2N_SCENE_LIVE: 0 the address's low 32 bits, 1 the high */
} O2nSceneSite;
/* The sizes in effect (o2n_scene_choice). */
typedef struct {
    bool on;               /* the game has scene_size sites: they apply */
    uint16_t rw, rh;       /* the render size: where the scene starts */
    uint16_t pw, ph;       /* the picture: O2N_OUTPUT_WIDTH x HEIGHT with an
                              upscaler, else the render size */
    uint16_t fw, fh;       /* the floor with dynamic resolution, else the render size */
    bool upscaler;         /* upscaling names a member of the upscale group */
    uint16_t cap;          /* size steps from the picture down to the render size */
    uint16_t steps;        /* size steps from the picture down to the floor (the
                              cap without dynamic resolution) */
    uint16_t fps;          /* the fps limit (0 off): the frame rate to aim for */
    uint8_t aim;           /* scene_aim (100 without the line) */
    float fps_budget;      /* what fps lines get: fps * 100 / aim */
    bool dyn;              /* dynamic resolution: on, an fps limit and a floor
                              below the render size */
} O2nSceneChoice;
/* The render sizes a game can offer, largest first (o2n_render_sizes). */
#define O2N_RENDER_SIZE_MAX 12
typedef struct {
    uint16_t w, h;
} O2nSize;

enum { O2N_BARRIER_L2_OFF = 0, O2N_BARRIER_L2_ON = 1, O2N_BARRIER_L2_ALTERNATE = 2 };
enum { O2N_BARRIER_ELIDE_OFF = 0, O2N_BARRIER_ELIDE_ON = 1, O2N_BARRIER_ELIDE_ALTERNATE = 2 };
enum { O2N_BARRIER_MERGE_OFF = 0, O2N_BARRIER_MERGE_ON = 1, O2N_BARRIER_MERGE_ALTERNATE = 2 };
/* gpu_compute_inval: on is 0, so a game.ini without the line invalidates. */
enum { O2N_COMPUTE_INVAL_ON = 0, O2N_COMPUTE_INVAL_OFF = 1, O2N_COMPUTE_INVAL_ALTERNATE = 2 };
enum { O2N_SVC_CORE3_OFF = 0, O2N_SVC_CORE3_ON = 1, O2N_SVC_CORE3_ALTERNATE = 2 };
enum { O2N_BIND_CACHE_OFF = 0, O2N_BIND_CACHE_ON = 1, O2N_BIND_CACHE_ALTERNATE = 2 };
enum { O2N_GS_FOLD_OFF = 0, O2N_GS_FOLD_ON = 1, O2N_GS_FOLD_ALTERNATE = 2 };
enum { O2N_LOCK_SPIN_OFF = 0, O2N_LOCK_SPIN_ON = 1, O2N_LOCK_SPIN_ALTERNATE = 2 };
enum {
    O2N_NVN_ASK_DRIVER = 0,
    O2N_NVN_ASK_REMEMBER = 1,
    O2N_NVN_ASK_SPILL = 2,
    O2N_NVN_ASK_ALTERNATE = 3
};
enum { O2N_TILED_CACHE_OFF = 0, O2N_TILED_CACHE_ON = 1, O2N_TILED_CACHE_ALTERNATE = 2 };
enum { O2N_MARK_TARGETS_OFF = 0, O2N_MARK_TARGETS_ON = 1, O2N_MARK_TARGETS_NOBLEND = 2 };
enum { O2N_ZCULL_ON = 0, O2N_ZCULL_OFF = 1 };
enum { O2N_CLOCK_LINE_OFF = 0, O2N_CLOCK_LINE_ON = 1 };
enum { O2N_COMPRESSION_OFF = 0, O2N_COMPRESSION_ON = 1 };
enum { O2N_CLEAR_SKIP_ON = 0, O2N_CLEAR_SKIP_OFF = 1, O2N_CLEAR_SKIP_ALTERNATE = 2 };
enum { O2N_SYNC_AHEAD_OFF = 0, O2N_SYNC_AHEAD_ON = 1, O2N_SYNC_AHEAD_ALTERNATE = 2 };
enum { O2N_RENDER_COND_ON = 0, O2N_RENDER_COND_OFF = 1, O2N_RENDER_COND_ALTERNATE = 2 };
enum { O2N_CACHED_POOLS_UNCACHED = 0, O2N_CACHED_POOLS_CACHED = 1 };
enum { O2N_DITHER_KEEP = 0, O2N_DITHER_FLAT = 1 };
enum { O2N_TS_NS = 0, O2N_TS_RAW = 1 };

/* A shader swap from game.ini:
     shader_swap = [@<option>] <key> <key> [note]
   Keys are pack keys (o2n/nvn_pack.h), 16 hex digits. While the option is on
   (always without one), the game's shader with the first key is loaded as
   the pack's module with the second key: a replacement written for that
   game, with the same bindings, built into the pack (or the fix pack) under
   its own key. Which shaders and what replaces them are per game (the
   profile); the mechanism is not. */
#define O2N_SHADER_SWAP_MAX 16
typedef struct {
    uint64_t from, to;
    uint8_t option; /* index into option + 1; 0: always */
} O2nShaderSwap;

/* A pixel shader whose own depth output is left out, from game.ini:
     shader_depth_off = [@<option>] <key> [note]
   While the option is on (always without one), the pack's module for the
   game's shader with that key is loaded as if it did not write depth: each
   pixel keeps the depth of its triangle, and the GPU can test depth before
   it runs the shader (it cannot for a shader that writes depth). The module
   is changed where uam builds it differently for such a shader: the program
   header's depth output bit, the ZCULL test mask and the 0x0d8 parameter.
   The shader still computes its depth; the GPU does not read it. Which
   shaders is per game (the profile); the mechanism is not. */
#define O2N_SHADER_DEPTH_OFF_MAX 64
typedef struct {
    uint64_t key;
    uint8_t option; /* index into option + 1; 0: always */
} O2nShaderDepthOff;

/* P3R fork: a word in the game's memory that the runtime flips between two values (game.ini cvar_alt). */
#define O2N_CVAR_ALT_MAX 8
typedef struct {
    char module[12];
    uint32_t offset;   /* from the module's start, 4-aligned */
    uint32_t is_float; /* the values were given as floats (f32), or as integers (i32) */
    uint32_t a, b;     /* the words written */
} O2nCvarAlt;

typedef struct {
    uint64_t title_id; /* the installed title that boots this folder */
    char name[O2N_NAME_MAX];
    /* Option sets, in file order. A malformed, duplicate or excess option
       line, or a patch naming a set not declared above it, sets
       option_bad_line (1-based); the boot then refuses. */
    O2nOption option[O2N_OPTION_MAX];
    uint32_t option_count;
    uint32_t option_bad_line;
    /* Word patches from the private profile (o2n/patch.h). */
    O2nPatch patch[O2N_PATCH_MAX];
    uint32_t patch_count;
    /* Patch lines that did not parse or did not fit: the boot refuses. */
    uint32_t patch_bad;
    uint32_t patch_bad_line; /* first such line (1-based) */
    /* Code lines (o2n/patch.h): words for the cave. The first line that did
       not parse, did not fit or set a word twice; the boot refuses. */
    O2nCode code;
    uint32_t code_bad_line;
    /* Scene size lines (O2nSceneSite above). A malformed or excess line
       sets scene_bad_line; the boot refuses. */
    O2nSceneSite scene_site[O2N_SCENE_SITE_MAX];
    uint32_t scene_site_count;
    uint16_t scene_step_w, scene_step_h; /* size_step; 0 without the line */
    /* scene_aim = <percent>, 50..100 (0 without the line: 100): the share
       of each frame the game's own resolution controller may fill. Its
       budget (fps lines, scene_gpu_time) is the frame at the fps limit
       times this share, so it steps down before frames run late. A bad or
       second line sets scene_bad_line. */
    uint8_t scene_aim;
    uint32_t scene_bad_line;
    /* The first "size = ..." line (1-based): render sizes are settings now
       (O2nConfig render_w/h), so the boot refuses a game.ini with one. */
    uint32_t size_old_line;
    /* Memory: from the profile's memory, lazy_heap_mib and lazy_chunk_kib.
       An invalid value keeps the default and sets mem_bad_line. */
    O2nMemoryMode memory;
    uint32_t lazy_heap_mib;  /* O2N_LAZY_HEAP_MIB_MIN..MAX */
    uint32_t lazy_chunk_kib; /* a power of two, 4..2048 */
    /* P3R fork: lazy_report = lazy|real. lazy (default): the memory totals (svcGetInfo 6, 7, 21, 22) count the lazy
       heap, so that a game can size a heap of lazy_heap_mib. real: the kernel's own totals, for a game that takes
       its memory with MapPhysicalMemory and keeps a small heap (P3R's UE: a 6 MiB heap, a 62 GiB address region),
       where a lazy total makes it budget memory the console does not have. The region answers stay lazy. */
    bool lazy_report_real;
    /* The first line of a key the runtime no longer takes (1-based, 0 if
       none) and which key it is (o2n_config_gone names it and says why):
       the boot refuses it. */
    uint32_t gone_line;
    uint32_t gone_key;
    uint32_t mem_bad_line;   /* first invalid memory line (1-based), 0 if none */
    /* handheld_clocks = retail | memory_1600 | system; retail without the
       line. An invalid value keeps retail and sets clocks_bad_line. */
    O2nHandheldClocks handheld_clocks;
    uint32_t clocks_bad_line;
    /* RomFS paths left out of the served image (romfs_hide lines), for files
       the console has no way to use (e.g. movies without a decoder for their
       codec): the game finds them missing and takes its own path for that.
       Relative to the romfs folder, '/'-separated, no leading or trailing
       '/'; a directory leaves out everything under it. An invalid or excess
       line sets romfs_hide_bad_line (1-based); the boot then refuses. */
    char romfs_hide[O2N_ROMFS_HIDE_MAX][O2N_ROMFS_HIDE_LEN];
    uint32_t romfs_hide_count;
    uint32_t romfs_hide_bad_line;
    /* The language the game is told it is to use (IApplicationFunctions
       21, GetDesiredLanguage), in place of the console's: a language code
       such as "en-US". Empty: the console's answer. An invalid value sets
       language_bad_line; the boot then refuses. */
    char language[8];
    uint32_t language_bad_line;
    /* Memory the stall report shows for a waiting thread (o2n/peek.h). An
       invalid or excess line sets stall_dump_bad_line; the boot refuses. */
    O2nPeek stall_dump[O2N_PEEK_MAX];
    uint32_t stall_dump_count;
    uint32_t stall_dump_bad_line;
    /* stall_samples = <s1> <s2>: the seconds after the game's first frame
       at which the stall report samples a game that keeps presenting, in
       place of 60 and 150; 5 <= s1 < s2 <= 3600. 0 0: the defaults. An
       invalid line sets stall_samples_bad_line; the boot refuses. */
    uint32_t stall_sample_s[2];
    uint32_t stall_samples_bad_line;
    /* cpu_profile = <start s> <length s> <hz> (o2n/cpuprof.h): a CPU profile of the game's threads, from start
       seconds after the first frame for length seconds; 0 <= start <= 3600, 1 <= length <= 600,
       10 <= hz <= 1000. Without the line: none. An invalid line sets cpu_profile_bad_line; the boot refuses. */
    uint32_t cpu_profile[3];
    uint32_t cpu_profile_bad_line;
    /* display_rate_test = <Hz> <start s> <length s> (P3R fork, sf77; docs/elastic-refresh.md; a watched test only):
       the handheld panel at <Hz> (45 to 60) through SaltyNX's command 11 from <start s> (0 to 3600) after boot
       for <length s> (5 to 600), then 60 again (o2n/refresh.h); 60 also on focus loss and when the game stops.
       display_rate_test = live (sf122): refresh_test[0] = 1, the PC sets each rate while somebody watches
       (g_o2n_refresh_live). Without the line: none. An invalid line sets refresh_test_bad_line; the boot refuses. */
    uint32_t refresh_test[3];
    uint32_t refresh_test_bad_line;
    /* nvn_discard_pool = <slot>: a diagnostic. In the NVN memory pool with
       that slot (1..7), textures that are not render targets get no GPU
       memory (they are not drawn; storage images included, since games set
       the image flag on loaded textures too), and when memory runs low the pool's lazy
       memory outside GPU blocks is given back, so loading cannot run out on
       that pool: a run then shows what the load needs and what comes after
       it. 0: off. An invalid line sets nvn_discard_bad_line; the boot
       refuses. */
    uint32_t nvn_discard_pool;
    uint32_t nvn_discard_bad_line;
    /* gpu_barrier_l2 = off | on | alternate: whether a game barrier that
       invalidates texture or shader caches also flushes and invalidates the
       GPU's L2 cache (O2N_BARRIER_L2_*). off, the default, is what the
       Switch 1 driver does: only barriers that ask for it (bit 0x100) flush
       the L2. deko3d also does it after every queue flush, and the runtime
       flushes after every submit. alternate switches with every frame
       pacing summary (600 frames), to compare the two in one run. An
       invalid line sets barrier_l2_bad_line; the boot refuses. */
    uint32_t barrier_l2;
    uint32_t barrier_l2_bad_line;
    /* gpu_barrier_elide = off | on | alternate (P3R fork): a game barrier
       that orders primitives (a wait for the GPU to go idle) is held back
       when its queue did only draws and clears into the targets still bound
       since the last barrier it sent; the next draw cannot read what they
       wrote unless it samples a bound target. A held barrier is sent before
       any other work (a target bind, compute, a copy, a fence, the end of
       the list) or before a draw that samples a bound target or has storage
       buffers or images; else it is dropped (O2N_BARRIER_ELIDE_*). P3R's
       interface pass sends one before nearly every textured quad. alternate
       switches with every frame pacing summary, like gpu_barrier_l2. An
       invalid line sets barrier_elide_bad_line; the boot refuses. */
    uint32_t barrier_elide;
    uint32_t barrier_elide_bad_line;
    /* gpu_barrier_merge = off | on | alternate (P3R fork; off when the line
       is missing; exp83: 256 game barriers a frame sent as 194 in the
       school, GPU busy 45.3 ms with and without): the game barriers that come one after another with only
       state binds between them (no draw, dispatch, clear, copy, uniform
       update, report, fence or wait) go to the GPU as one barrier with all
       their bits, sent before the next record that does work or at the end
       of the list. P3R sends ~200 a frame, ~110 of them in runs before a
       target bind; each one that orders primitives is a wait for idle
       (O2N_BARRIER_MERGE_*). alternate switches with every frame pacing
       summary, like gpu_barrier_l2. An invalid line sets
       barrier_merge_bad_line; the boot refuses. */
    uint32_t barrier_merge;
    uint32_t barrier_merge_bad_line;
    /* gpu_compute_inval = on | off | alternate (P3R fork; on when the line
       is missing): a game barrier that orders work after a compute dispatch
       also invalidates the texture and shader caches (deko3d
       DkInvalidateFlags_Image and _Shader), as the game's Switch 2 driver
       makes compute stores visible without the bits (P3R's light grid
       compaction reads the injection's image stores as a texture buffer
       after a barrier of bits 0x21). alternate switches with every
       frame pacing summary (O2N_COMPUTE_INVAL_*). An invalid line sets
       compute_inval_bad_line; the boot refuses. */
    uint32_t compute_inval;
    uint32_t compute_inval_bad_line;
    /* gpu_bind_cache = off | on | alternate: whether a draw sends only the
       graphics bindings (uniform and storage buffers, textures, images)
       that changed since its queue last sent them, adjacent slots in one
       call (O2N_BIND_CACHE_*), instead of all of them. alternate switches
       with every frame pacing summary, like gpu_barrier_l2. An invalid line
       sets bind_cache_bad_line; the boot refuses. */
    uint32_t bind_cache;
    uint32_t bind_cache_bad_line;
    /* gpu_gs_fold = off | on | alternate: whether a draw through a
       pass-through geometry shader whose viewport mask and layer come only
       from uniform buffers is sent once for each viewport it goes to, with
       no geometry stage (O2N_GS_FOLD_*, o2n/gsfold.h; the shaders listed in
       the pack's shaders.gsfold). On by default. alternate switches with
       every frame pacing summary, like gpu_barrier_l2. An invalid line sets
       gs_fold_bad_line; the boot refuses. */
    uint32_t gs_fold;
    uint32_t gs_fold_bad_line;
    /* lock_spin = off | on | alternate: whether the call gate, before the
       kernel's wait for a game lock (svcArbitrateLock), checks the lock word
       for a few microseconds in case its owner frees it (O2N_LOCK_SPIN_*,
       o2n/lockspin.h). Off by default. alternate switches with every frame
       pacing summary, after the gpu_ switches. An invalid line sets
       lock_spin_bad_line; the boot refuses. */
    uint32_t lock_spin;
    uint32_t lock_spin_bad_line;
    /* nvn_command_ask = driver | remember | spill | alternate: what the
       recorder asks a game's command memory callback for (O2N_NVN_ASK_*,
       o2n/nvn_cmd.h). driver (the default): what the Switch 2 driver asks.
       remember: the first ask after the game sets up a command buffer again
       is for what its last round wrote. spill: a command buffer the game
       finalized and set up again goes on in the runtime's own memory
       instead of asking. alternate: spill and driver in turns, switching
       with every frame pacing summary. An invalid line sets
       nvn_command_ask_bad_line; the boot refuses. */
    uint32_t nvn_command_ask;
    uint32_t nvn_command_ask_bad_line;
    /* nvn_command_min = 512 | 1024 | 2048 | 4096 | 8192 | 16384: the
       device's least command memory (COMMAND_BUFFER_MIN_COMMAND_SIZE) and
       the least the recorder asks a game's command memory callback for, in
       bytes (0 when not set: 512, the Switch 2 driver's). A game that sets
       its command buffers up from that size gets larger first blocks and
       calls its callback less. An invalid line sets
       nvn_command_min_bad_line; the boot refuses. */
    uint32_t nvn_command_min;
    uint32_t nvn_command_min_bad_line;
    /* present_pacing = off | on: whether the game thread that presents
       sleeps after each present, so that its next frame begins later and
       its picture reaches the display with less wait (nvn.c present_pace).
       Off by default. An invalid line sets present_pacing_bad_line; the
       boot refuses. */
    bool present_pacing;
    uint32_t present_pacing_bad_line;
    /* gpu_swapchain_images = game | 2 | 3 | 4 (0 game, the default: as many
       screen images as the game's window has textures, 2 or 3; else that
       many): with fewer, a finished picture waits less in line before it is
       shown, and a late frame shows the last picture once more sooner; with
       more, the present waits less often for the display to give an image
       back. A bad value sets swapchain_images_bad_line; the boot refuses. */
    uint32_t swapchain_images;
    uint32_t swapchain_images_bad_line;
    /* gpu_clear_skip = on | off | alternate: whether a clear that repeats
       the last one exactly (same targets, values and masks, a scissor
       inside the earlier one, nothing that writes memory in between, one
       submit) is left out (O2N_CLEAR_SKIP_*, o2n/clearskip.h). On by
       default. alternate switches with every frame pacing summary, like
       gpu_barrier_l2. An invalid line sets clear_skip_bad_line; the boot
       refuses. */
    uint32_t clear_skip;
    uint32_t clear_skip_bad_line;
    /* gpu_async_submit = on | off: whether the game's submits, queue fences,
       queue waits and presents return once queued, the graphics service
       thread running them in order while the game goes on (on, the default,
       0), or each waits until the service thread has run it (off, 1).
       An invalid line sets
       async_submit_bad_line; the boot refuses. */
    uint32_t async_submit_off;
    uint32_t async_submit_bad_line;
    /* gpu_sync_ahead = off | on | alternate: whether a sync wait the present
       gate's thread makes in a frame that is not shown, for a fence a shown
       frame queued, is answered once the service thread has run that
       fence, before the GPU has passed it (O2N_SYNC_AHEAD_*): the game
       prepares the frame that is not shown while the GPU still draws the
       shown one. Only for a game whose frames that are not shown write
       nothing the GPU still reads (docs/architecture.md, "Sync waits
       answered ahead"). Off by default. alternate switches with every
       frame pacing summary, like gpu_barrier_l2. An invalid line sets
       sync_ahead_bad_line; the boot refuses. */
    uint32_t sync_ahead;
    uint32_t sync_ahead_bad_line;
    /* gpu_render_condition = on | off | alternate: whether the game's
       conditional rendering (nvnCommandBufferSetRenderEnableConditional:
       its occlusion tests) reaches the GPU (O2N_RENDER_COND_*). On by
       default. Off draws everything, as when the call was not supported:
       to tell whether a picture fault comes from the condition.
       alternate switches with every frame pacing summary, like
       gpu_barrier_l2. An invalid line sets render_cond_bad_line; the boot
       refuses. */
    uint32_t render_cond;
    uint32_t render_cond_bad_line;
    /* gpu_tiled_cache = off | on | alternate: whether the game's
       nvnCommandBufferSetTiledCacheAction calls reach the GPU's tiled cache
       (binning) (O2N_TILED_CACHE_*). off drops them, as deko3d never turns
       the tiled cache on. alternate switches with every frame pacing summary,
       like gpu_barrier_l2. An invalid line sets tiled_cache_bad_line; the
       boot refuses. */
    uint32_t tiled_cache;
    uint32_t tiled_cache_bad_line;
    /* gpu_mark_targets = off | on | noblend: a diagnostic (P3R fork). With
       it on, the replay clears 64x64 squares into the game's window
       textures: magenta at 208,103 and 928,508 right after each bind whose
       first colour target is a window texture, cyan at 688,103 and 992,508
       right before the bind that ends such a pass (the window texture still
       bound). They cover the pass readback's grid points 240,135 and
       720,135, lie in its centre crop, and the magenta one covers the
       present probe's centre. A square read back says clears into the
       window texture land; the readback's other points say whether the
       game's draws do (its first UI draw is an opaque black quad over the
       whole target). It also probes the first draws into a window texture
       after present 600: vertex buffer 0 and the index buffer as the GPU
       copies them right before the draw, next to what the CPU reads there,
       logged at the next present. noblend also binds the game's colour
       states with blending off while a window texture is bound. Off
       (O2N_MARK_TARGETS_OFF) by default. An invalid line sets
       mark_targets_bad_line; the boot refuses. */
    uint32_t mark_targets;
    uint32_t mark_targets_bad_line;
    /* gpu_zcull = on | off (P3R fork): whether the game's deko3d queues use
       the GPU's zcull (coarse depth and stencil culling; O2N_ZCULL_*). On
       by default, as deko3d makes queues. deko3d binds colour targets
       without a depth target by turning the depth target off and leaving
       zcull as the last depth target set it, where the Switch 1 driver
       also clears a zcull feature of its macro state; off makes the queues
       without zcull (deko3d's DkQueueFlags_DisableZcull), to tell whether
       draws lost in passes without a depth target come from it. An invalid
       line sets zcull_bad_line; the boot refuses. */
    uint32_t zcull;
    uint32_t zcull_bad_line;
    /* clock_line = off | on (P3R fork): the CPU, GPU and memory clocks in the
       frame pacing summaries (O2N_CLOCK_LINE_*). clkrst is hosted by pcv,
       which has a fixed number of sessions for the whole console, and sys-clk
       and its overlays take many of them: pcv aborts the console when they
       run out. The runtime cannot open a service after the boot (the
       application's one sm session is the game's), so off (the default)
       reads the clocks once at boot and keeps no pcv session; on keeps the
       clkrst service session (one) for test runs and opens a module session
       only for each read. An invalid line sets clock_line_bad_line; the boot
       refuses. */
    uint32_t clock_line;
    uint32_t clock_line_bad_line;
    /* gpu_compression = off | on (P3R fork): the GPU's compression for the
       game's render targets (O2N_COMPRESSION_*). Every one of P3R's memory
       pools and render targets asks for it (NVN's COMPRESSIBLE flags), and the
       runtime laid them out without. On: a 2D single-sample render target of
       a renderable or depth format that asks for it gets deko3d's
       HwCompression layout (64 KiB aligned) and a GPU mapping of its own pages
       with that compressible page kind, so the driver gives just those pages
       compression tags; where that mapping fails it gets the plain layout.
       Off by default. An invalid line sets compression_bad_line; the boot
       refuses. */
    uint32_t compression;
    uint32_t compression_bad_line;
    /* gpu_cached_pools = uncached | cached: how the GPU memory blocks over
       the game's CPU-cached memory pools map their memory for the CPU
       (O2N_CACHED_POOLS_*). The Switch 2's nvnMemoryPoolFlushMappedRange
       does nothing, so its games write such pools without flushing; the
       Switch 1's GPU does not see the CPU's caches, so uncached (the
       default) maps them uncached for the CPU, as a Switch 1 game's
       CPU-uncached pools are; cached keeps the CPU's caches (the game's
       writes reach the GPU only when they leave the cache). An invalid line
       sets cached_pools_bad_line; the boot refuses. */
    uint32_t cached_pools;
    uint32_t cached_pools_bad_line;
    /* gpu_max_anisotropy = [@<option>] 1 | 2 | 4 | 8 | 16: the most
       anisotropic filtering a sampler gets; 0 (no line): what the game asks
       for. A line with an option (declared above) holds only while that
       option is on, in max_aniso_opt (0: none for that option); the lowest
       of those that are on and the plain line wins. An invalid line sets
       max_aniso_bad_line; the boot refuses. */
    uint32_t max_aniso;
    uint32_t max_aniso_bad_line;
    uint8_t max_aniso_opt[O2N_OPTION_MAX];
    /* gpu_lod_bias_aniso = <-4.00 .. 4.00> (P3R fork): a level-of-detail bias
       added to every sampler the game asks anisotropic filtering of (more than
       1x) that has mip levels: the materials of the 3D scene, not the interface
       or the post passes. Drawn below the output size (P3R's dynamic resolution
       floor is 70 %), the GPU picks levels for the smaller grid; UE gives the
       views a bias of log2 of the fraction only with temporal upscaling. In
       hundredths; 0 without the line. An invalid line sets
       lod_bias_aniso_bad_line; the boot refuses. */
    int32_t lod_bias_aniso_x100;
    uint32_t lod_bias_aniso_bad_line;
    /* game_core3 = on | off (P3R fork): the game's threads may run on cores 0-3, not 0-2, when the
       process may use core 3 (an NPDM with highest_cpu_id 3 in the title or the exefs override): a
       thread the game puts on any core, or names core 3 for, keeps core 3; cores from 4 fold onto 0..3
       (gate.c). Off without the line. An invalid line sets game_core3_bad_line; the boot refuses.
       workers [<priority>] (sf112; notes): only threads of a lower priority than that (a higher number,
       41 without one) get core 3; the main thread (28), the audio thread (36) and the render threads stay on 0-2, away
       from the system's services there. game_core3_min_prio: 0 every thread. */
    bool game_core3;
    int32_t game_core3_min_prio;
    uint32_t game_core3_bad_line;
    /* service_core3 = on | off | alternate (P3R fork): where the graphics service thread runs when the
       process may use core 3: on (the default) core 3 as its ideal core with every core in its mask, off
       the game's cores 0-2, alternate switching with every frame pacing summary (O2N_SVC_CORE3_*, stored plus one: 0 without
       the line). An invalid line sets service_core3_bad_line; the boot refuses. */
    uint32_t service_core3;
    uint32_t service_core3_bad_line;
    /* service_core3_priority = 24..59 (P3R fork): the graphics service thread's priority while it runs on core 3, which
       it shares with the system's threads (audio, input, the homebrew services); on cores 0-2 it keeps 26, above
       the game's 44. 0 without the line: 26 there too. An invalid line sets service_core3_priority_bad_line; the boot
       refuses. */
    uint32_t service_core3_priority;
    uint32_t service_core3_priority_bad_line;
    /* gpu_quad_clear = off | on | alternate (P3R fork, nvn_dk.c qc_draw): a quad of one colour over a whole
       render target drawn with UE's FDefaultVS/FDefaultPS (P3R's interface layers clear themselves so, some
       0.6 ms each at 1920x1080) becomes a colour clear of the channels it writes, or is left out when it
       writes none. alternate switches with every frame pacing summary. Off without the line. An invalid
       line sets quad_clear_bad_line; the boot refuses. */
    uint32_t quad_clear;
    uint32_t quad_clear_bad_line;
    /* fps_adaptive = <fps> (P3R fork, nvn.c present_limit): with fps_limit, presents drop to this rate while the
       frames keep missing fps_limit's interval (by the game thread's time or the GPU's) and go back once they fit
       again, so a scene the console cannot hold at fps_limit runs evenly at the lower rate. 10 to 60; 0 or no
       line: off. An invalid line sets fps_adaptive_bad_line; the boot refuses. */
    uint32_t fps_adaptive;
    uint32_t fps_adaptive_bad_line;
    /* fps_adaptive_up = <percent> (P3R fork, sf73; note #977/#981): fps_adaptive goes back up after a
       run of frames that needed less than this percent of fps_limit's interval (50 to 100; 0 or no line: 15/16, as
       before). With a percent, a try that falls back keeps the GPU time it was made at, and the next try waits for
       frames whose GPU time is at least 0.3 ms below it (until the higher rate holds once). An invalid line sets
       fps_adaptive_up_bad_line; the boot refuses. */
    uint32_t fps_adaptive_up;
    /* (sf86; notes) fps_adaptive_up = <percent> <frames>: the good frames in a row the way up needs
       (16 to 256; without the number FA_RING, 32), doubled after each failed try as before. */
    uint32_t fps_adaptive_up_frames;
    uint32_t fps_adaptive_up_bad_line;
    /* gpu_point_fold = off | on | alternate (P3R fork, o2n/pointfold.h, nvn_dk.c pf_*): draws through a one-pass
       point light shadow geometry shader the pack's shaders.pointfold lists, with a folded vertex shader for their
       vertex shader, go out once per cube face with no geometry stage (after this boot's GPU test showed the layer
       register at work). Alternate: on in every second frame pacing summary. Off by default. An invalid line sets
       point_fold_bad_line; the boot refuses. */
    uint32_t point_fold;
    uint32_t point_fold_bad_line;
    /* gpu_dither_skip = off | on | alternate (P3R fork, nvn_dk.c dith_*): into a depth-only target set, a draw whose
       pixel shader the pack's shaders.dither lists as a dither fade (its only discard tests a uniform buffer word
       against 0.833299994; workshop/dither_scan.py) goes out with no pixel shader while that word is at least the
       threshold (or NaN): it cannot discard and its outputs are not read, so the depth is the same. A draw whose
       pixel shader only discards is skipped. Alternate: on in every second frame pacing summary. Off by default. An
       invalid line sets dither_skip_bad_line; the boot refuses. */
    uint32_t dither_skip;
    uint32_t dither_skip_bad_line;
    /* gpu_vs_probe = off | on | alternate | split (P3R fork, nvn_dk.c vsp_*; D1 of the notes' plan): a draw into a
       depth-only target set that goes out with no pixel shader (gpu_dither_skip bared it, or the game bound none),
       through a vertex shader the pack's shaders.vsprobe lists, goes through that list's variant instead; never with
       a tessellation or geometry program bound, never points, never a variant that writes other clip distances or
       system values. on: variant a (position only: the same gl_Position, no generic attributes; the play setting,
       with notes/d1's proven set). alternate, per frame pacing summary in turn: the game's own, a, b (a with
       every position outside the clip volume) and the draw skipped (a bound; its shadow is missing: measurement only).
       split, in turn: the game's own, a, a with the table's group 1 skipped, a with group 2 skipped, all skipped
       (measurement only). check: every draw keeps the game's vertex shader; in a draw dump each listed draw is then
       replayed with depth EQUAL and no depth or stencil writes, once with the game's shader, once with variant a and
       once with b if the row has one, each counted (samples passed): identical positions give equal counts (a
       proof of a, and of b's difference as the test's own control). Off by default. An invalid line sets
       vs_probe_bad_line; the boot refuses. */
    uint32_t vs_probe;
    uint32_t vs_probe_bad_line;
    /* gpu_fs_split = off | on | alternate (P3R fork, nvn_dk.c fsp_*; the notes' c1+c2 for the model-1 lighting
       shaders): a draw through a pixel shader the pack's shaders.fsplit lists goes out twice, through its c1 and then
       its c2, both variants in the fix pack. c1 shades the pixels of one shading model and discards the rest, c2 the
       rest, so each pixel is shaded once and by a shader allocated only the registers of its own path (one shader with
       both paths runs the short one at the long one's occupancy). alternate: on and off by frame pacing summary. Off by
       default. An invalid line sets fs_split_bad_line; the boot refuses. */
    uint32_t fs_split;
    uint32_t fs_split_bad_line;
    /* gpu_alpha_scissor = off | on | alternate (P3R fork, nvn_dk.c asc_*; D5 of the notes' plan): per colour
       texture, a rectangle outside which its alpha is known to be 0 (made by a full-target clear to alpha 0, grown by
       the window bounds of later draws through the interface's vertex shader that can raise alpha, dropped by
       anything else that can write it). A draw into it that changes no pixel whose alpha is 0 (colour blended with
       source factor Zero or DstAlpha and destination factor One or InvDstAlpha, alpha kept at 0) goes out with
       scissor 0 cut to the rectangle, or is left out when nothing is left: the minimap's two full-screen composites,
       twice a frame. Bit-exact on RGBA8 and BGRA8 targets. Alternate: on in every second frame pacing summary. Off by
       default. An invalid line sets alpha_scissor_bad_line; the boot refuses. */
    uint32_t alpha_scissor;
    uint32_t alpha_scissor_bad_line;
    /* gpu_taau = off | on | alternate | measure (P3R fork, nvn_taau.c; notes/upscaler; measure cycles per frame
       pacing summary through the game's dispatch, the passes, the fetch-only passes and pass 2 with one history read,
       measuring only): the notes' temporal upscaler
       (two fragment passes on a queue of its own) in place of UE 4.27's MainUpsampling dispatch, for the permutations
       nvn_dk.c k_taau_keys maps; with the TAA pak (r.DefaultFeature.AntiAliasing 2, r.TemporalAA.Upsampling 1,
       r.TemporalAA.R11G11B10History 0). A first-use self-check keeps it off unless gl_FragCoord's rows are memory's.
       Alternate: on in every second frame pacing summary. Off by default. An invalid line sets taau_bad_line; the
       boot refuses. */
    uint32_t taau;
    uint32_t taau_bad_line;
    /* gpu_taau3 = off | on | alternate (P3R fork, nvn_taau.c o2n_taau3_*; notes/upscaler/v3-after-tonemap.md):
       the notes' upscaler version 3 after the tone mapper, with pak switch1t3 (the game's TAA on without upsampling,
       16 jitter positions). The game's TAA dispatch becomes a plain copy of its input to its output (the chain sees the
       jittered picture), and FUpscalePS's draw (5199e5f6) becomes the upscaler's two passes. alternate: on and off by
       frame pacing summary. Off by default. An invalid line sets taau3_bad_line; the boot refuses. */
    uint32_t taau3;
    uint32_t taau3_bad_line;
    /* gpu_taau3_alias = off | on (P3R fork): with gpu_taau3 in force, the TAA dispatch's copy goes: for the rest of
       that frame every texture binding that names the TAA's output reads its input instead (the same values the copy
       would have put there; 0.74 ms of blit and barrier in exp168). Off by default. An invalid line sets
       taau3_alias_bad_line; the boot refuses. */
    uint32_t taau3_alias;
    uint32_t taau3_alias_bad_line;
    /* gpu_taau3_sharp = off | on (P3R fork): the v3 upscaler's pass 2 with the notes' built-in sharpening
       (notes/upscaler/out3/pass2_sharp.dksh: the shown picture pushed from the middle of pass 1's box, never
       past it; the history stays unsharpened). Off by default. An invalid line sets taau3_sharp_bad_line; the boot
       refuses. */
    uint32_t taau3_sharp;
    uint32_t taau3_sharp_bad_line;
    /* gpu_taau3_lock = off | on | edge (P3R fork): the v3 upscaler's thin-line lock pair (notes/upscaler/out3/
       pass1_lock.dksh + pass2_lock2.dksh, sharpening included; takes precedence over gpu_taau3_sharp): lines thinner
       than an input pixel keep their history for a few still frames instead of breaking into dashes. edge (1 on,
       2 edge) is the notes' edge pair instead (out3/pass1_edge + pass2_edge, msg #879): the lock, plus pass 1
       marks background pixels that took a nearer surface's motion in o_min's alpha, and pass 2 neither holds nor
       sharpens there (no dots around moving people). slim (3, P3R fork sf72; note #973) is the edge
       pair with less memory (out3/pass1_slim + pass2_slim): one RG16F motion target and two R16F depth targets in
       turn instead of two RGBA16F, 21 MiB instead of 28. Off by default. An invalid line sets taau3_lock_bad_line;
       the boot refuses. */
    uint32_t taau3_lock;
    uint32_t taau3_lock_bad_line;
    /* gpu_cuts = off | velocity | hulls | both | cycle (P3R fork, note #868/#869; a MEASUREMENT until the
       user has seen the hulls' shots): velocity leaves out the draws into the velocity target (a lone full-size colour
       target of NVN format 0x2a), which nothing reads without the game's TAA or the v3 upscaler (never while either ran
       in the last frames; the draws write no depth); hulls leaves out the characters' outline hulls in shadow maps
       (vertex shaders 1a9526b8c7073218, e824c8d27747aad8, 96c502615018e980 into a depth-only target of format 0x34;
       not exact: a shadow edge may move by a texel); cycle goes through none, velocity, hulls, both by frame pacing
       summary. Off by default. An invalid line sets cuts_bad_line; the boot refuses. */
    uint32_t cuts;
    uint32_t cuts_bad_line;
    /* cvar_alt = <module>+0x<offset> f32|i32 <a> <b> (P3R fork, a MEASUREMENT): the 32-bit word at the module offset
       (a console variable's value in the game's memory; the two shadowed copies of a TConsoleVariableData are two
       lines) flips between a and b at each frame pacing summary, like the switches set to alternate: one phase for
       all the lines, a first (nothing written), b in the next summary, and so on. The word must hold a or b before
       each write (the game's own value, or the runtime's last write); a line whose word holds anything else stops,
       and the summary says what was there. At most O2N_CVAR_ALT_MAX lines. An invalid line sets cvar_alt_bad_line;
       the boot refuses, and also when the module is missing or the offset is past its image. */
    O2nCvarAlt cvar_alt[O2N_CVAR_ALT_MAX];
    uint32_t cvar_alt_count;
    uint32_t cvar_alt_bad_line;
    /* gpu_ilist = off | a | b | cycle (P3R fork, a MEASUREMENT; note #886/#889): an indexed draw whose
       index data is one of shaders.ilist's (next to the pack: workshop/ilist_pack.py from notes/lod/lists, the
       crowd's four meshes) draws the notes' thinner list of that level instead, in every pass (the same list for
       the same mesh in a frame, so the G-buffer's depth EQUAL holds). a and b are the levels; cycle goes through the
       game's, a and b by frame pacing summary. Recognised by content: sha256 over the index bytes at first sight,
       four words re-checked once a frame. Changes the picture: never for play before a player has seen it. Off by
       default. An invalid line sets ilist_bad_line; the boot refuses. */
    uint32_t ilist;
    uint32_t ilist_bad_line;
    /* gpu_lut_keep = off | count | on | cycle (P3R fork; notes): the colour grading table (UE's
       CombineLUTs: FWriteToSliceVS 7c594edd0141d0da, FWriteToSliceGS 5434b4736591befe and FLUTBlenderPS
       d3c719b24c30bc7d, 4 vertices x 32 instances into one 32x32x32 target of NVN format 0x3d) goes out only when its
       inputs (the two shaders' binding 0 uniform bytes, the target) differ from the last one's, or anything may have
       written the target since; otherwise the target keeps what the last one wrote, so the picture is the same to the
       bit. count draws every time and counts what would be kept; cycle goes through count and on by frame pacing
       summary. Off by default. An invalid line sets lut_keep_bad_line; the boot refuses. */
    uint32_t lut_keep;
    uint32_t lut_keep_bad_line;
    /* gpu_shadow_census = off | on (P3R fork, a MEASUREMENT; notes): per shadow map (a depth-only
       target of NVN format 0x34), the draws a frame whose signature (shaders, draw, buffers, the uniform bytes they
       read, textures, viewport) equals one of the map's last frame, with an audit of vertex and index bytes under
       equal signatures; a window line per map. Draws nothing differently. Off by default. An invalid line sets
       shadow_census_bad_line; the boot refuses. */
    uint32_t shadow_census;
    uint32_t shadow_census_bad_line;
    /* gpu_shadow_copy = off | on | check (P3R fork; note #920/#921): UE's copy of a lamp's cached static
       shadow into its map (a clear, then one draw writing gl_FragDepth from the cached depth: 2D maps into the
       viewport's rectangle, cube maps into all six faces) goes out as copy engine copies of the same rectangle
       instead (the notes: each pixel reads its own texel, a face its own face, so the draw is a copy). check takes
       turns by frame pacing window between the game's draw and the image copy and reads one copy in eight back,
       target against source, byte for byte. Off by default. An invalid line sets shadow_copy_bad_line; the boot
       refuses. */
    uint32_t shadow_copy;
    uint32_t shadow_copy_bad_line;
    /* gpu_tlv_half = off | on | alternate | loaded (P3R fork; notes): the translucency lighting volume's
       injection and filter pixel shaders (a31da503, f8dbf8ff, da7de4c2, 5bb780ec) go out as the notes' variants
       that write only target 0, the ambient volume (keys f5a0 + the key's low 48 bits in the fix pack), with target 1's
       colour writes masked off: P3R's translucent draws sample only the ambient volumes. A blended draw that samples a
       volume this pass wrote as target 1 sends the rest of the boot back to the game's shaders (logged). alternate
       takes turns by frame pacing summary; loaded (sf185) is off until g_o2n_tlv_on is set while the game runs. Off by default.
       An invalid line sets tlv_half_bad_line; the boot refuses. */
    uint32_t tlv_half;
    uint32_t tlv_half_bad_line;
    /* gpu_cut_outlines = off | on | alternate (P3R fork, sf71; notes; a MEASUREMENT: it changes the
       picture): the characters' outline copies are left out of the main view, all three passes in the same frame:
       vertex shaders 9ac44b25f8f5b92c (the depth pass), 2eab449b0689386f (the G-buffer) and 7726c4e66b80330d
       (velocity), into any target but a shadow map's (format 0x34). alternate takes turns by frame pacing summary.
       velocity and velocity_alternate (sf79; note #1007 and #1010) leave out only 7726c4e66b80330d, the
       velocity pass's copies, and keep the depth pass's and the G-buffer's: v3 takes a pixel's motion from its
       nearest neighbour, the body in front of the line. Not bit-exact, so still a MEASUREMENT until pictures pass.
       small [<percent>] and small_alternate [<percent>] (sf108; notes) leave out, in all three passes, the
       outlines of people whose height on the screen is under that many percent of the screen's (35): their line is thinner than
       half a pixel of the input picture and hits it in one frame and misses it in the next.
       Off by default. An invalid line sets cut_outlines_bad_line; the boot refuses. */
    uint32_t cut_outlines;
    uint32_t cut_outlines_small; /* percent */
    uint32_t cut_outlines_bad_line;
    /* gpu_cond_skip = off | on | alternate | count (P3R fork, sf110; note #1096 and #1099): every draw of
       the depth prepass (depth only, into the depth target the G-buffer pass binds) reports the samples passed just before
       and just after it; a G-buffer draw of the same primitive with the same draw (prim, index buffer address and type,
       count, base vertex, instances) goes out under the 3D engine's render condition "those two differ", so the GPU skips
       it when its prepass draw passed nothing: every pixel of it lay behind what was drawn before, and the depth there
       only comes nearer, so the G-buffer's test cannot pass either. Exact. A G-buffer draw without such a prepass draw
       reports its own pair, and a velocity draw goes out under its primitive's pair from either pass (people). The
       primitive: the address of its uniform buffer (0x240 to 0x260 bytes) when one is bound, else the primitive id
       stream's values (attribute 13, per instance). A key seen twice in one frame's prepass is not used; the game's own
       condition is never replaced. count reports and counts without conditions, alternate switches the conditions with
       every frame pacing summary. Off by default. An invalid line sets cond_skip_bad_line; the boot refuses.
       (sf117) velocity draws only. (twins) on prepass, on prepass alternate, on prepass count: the G-buffer draws again, under the report of a prepass
       draw that went out without a pixel shader and puts its vertices at the same places to the bit (nvn_dk.c ck_twin, ck_class.h). Bits 4 and 5: 1 on,
       2 alternate (the prepass half only, by summary), 3 count (reports and checks, no condition). Needs gpu_bind_cache = on. */
    uint32_t cond_skip;
    uint32_t cond_skip_bad_line;
    /* gpu_framegen = off | on | loaded (P3R fork, sf163; notes/framegen): between two frames the screen shows a made
       picture, half way between them, so 30 frames a second show as 60 pictures. It is drawn right after the upscaler's
       passes out of their motion, depth and history; the interface goes into both pictures at once (the pixel shader's one
       colour to two targets, by the hardware), and the frame's own picture is shown one refresh later than without it.
       Needs gpu_taau3 with gpu_taau3_lock = slim and gpu_present_direct; the window gets five images. A frame without usable
       history (a camera cut), in the port's menu or with its picture copied shows alone, as without the setting. loaded
       sets it up and leaves it off until a test switches g_o2n_fg_on. Off by default. An invalid line sets
       framegen_bad_line; the boot refuses. */
    uint32_t framegen;
    /* gpu_framegen = on ahead | loaded ahead (P3R fork, sf275; notes/framegen/ahead): the made picture comes after the frame's own, which goes to the screen at once: made of it alone, by the camera of the next frame, on a queue of its own while that frame is
       being drawn. No refresh and no drawing between a frame's end and the screen: a made picture costs no delay. */
    bool framegen_ahead;
    /* gpu_framegen = on late | loaded late (P3R fork, sf352): ahead of time, but nothing that moves by itself is guessed: in a frame's own picture people are on their way from the pose before to this one, and with the pictures made of it they
       arrive. The world and the camera without a delay, people as even as between two frames, half a frame behind the world. */
    bool framegen_late;
    /* gpu_framegen = on drawn | loaded drawn (P3R fork, sf368; notes/framegen/people): as late, but people are not sent on their way texel by texel: the vertices of the game's velocity pass are kept and their triangles drawn once more half way between the two poses. */
    bool framegen_drawn;
    uint32_t framegen_bad_line;
    /* gpu_box_blur = off | on | loaded | even (P3R fork, sf171; runtime/nvn_post.c, notes/box_blur): the town map's blur, whose
       shader reads 121 places of the picture for every pixel, as two passes of 11 reads that give the same picture (needs gpu_taau3
       with gpu_taau3_lock = slim, whose memory it borrows; else the game's shader stays). even: the blur is also as wide on the screen
       as at full resolution, without the dark right and lower edge the game's has at a lower one. loaded: off until a test sets
       g_o2n_box_on (1 as on, 2 as even). Off by default. An invalid line sets box_blur_bad_line; the boot refuses. */
    uint32_t box_blur;
    uint32_t box_blur_bad_line;
    /* pacing = off, or on | loaded, <module>+0x<offset> 0x<word there> 0x<the engine's switch for a fixed step> 0x<its fixed step> (P3R fork,
       sf194; o2n/pacing.h, notes/pacing): the engine steps by whole refreshes of the display and its frames are shown for as many. The
       offset is the engine's UpdateTimeAndHandleMaxTickRate, the two others FApp::bUseFixedTimeStep and FApp::FixedDeltaTime (offsets in the
       module). loaded: off until g_o2n_pace_on is set. Off by default. An invalid line sets pacing_bad_line; the boot refuses. */
    uint32_t pacing;
    O2nPatch pacing_at;
    uint64_t pacing_fixed, pacing_step;
    uint32_t pacing_bad_line;
    /* pacing_ui = <module>+0x<offset> 0x<word there> (P3R fork, sf205): FSlateApplication::Tick, whose clock then goes by the paced frames too.
       An invalid line sets pacing_ui_bad_line; the boot refuses. */
    O2nPatch pacing_ui_at;
    bool pacing_ui;
    uint32_t pacing_ui_bad_line;
    /* previous_pose = off, or on | loaded, <module>+0x<offset> 0x<word there> <module>+0x<offset> 0x<word there> (P3R fork, sf223; o2n/posefix.h,
       notes/pose): a skinned mesh's motion goes by the pose it had in the last picture also when the engine takes that for lost. The offsets are
       FSkeletalMeshObjectGPUSkin::UpdateDynamicData_RenderThread and FGPUBaseSkinVertexFactory::FShaderDataType::UpdateBoneData. loaded: off until
       g_o2n_pose_on is set. Off by default. An invalid line sets previous_pose_bad_line; the boot refuses. */
    uint32_t previous_pose;
    O2nPatch previous_pose_at[3]; /* (sf349t) the third may be left out: what turns at once (posefix.h) */
    uint32_t previous_pose_n;
    uint32_t previous_pose_bad_line;
    /* collect_calm = on | loaded <module>+0x<offset> 0x<word there> <module>+0x<offset> 0x<word there> 0x<gc.TimeBetweenPurgingPendingKillObjects>
       [0x<caller>:now | 0x<caller>:soon ...] (P3R fork, sf245 to sf247; o2n/gccalm.h): the engine's garbage collection when nobody sees it. The functions are
       UEngine::ConditionalCollectGarbage and UEngine::ForceGarbageCollection; the variable a float in the same module; then up to 8 places the second one's callers
       come back to: those whose wish passes at once, and those for a level gone. loaded: off until g_o2n_gc_calm is set. Off without the line. An invalid line sets collect_calm_bad_line; the boot refuses. */
    uint32_t collect_calm; /* 1 on, 2 loaded */
    O2nPatch collect_calm_at[2];
    uint64_t collect_calm_time;
    uint32_t collect_calm_callers[8]; /* the offset, + 1 now, + 2 soon */
    uint32_t collect_calm_bad_line;
    /* nav_behind = <module>+0x<offset> 0x<word there> (P3R fork, sf252; o2n/navwork.h): the engine's task that makes a tile of the navigation
       (FAsyncTask<FRecastTileGeneratorWrapper>::DoThreadedWork) runs behind the workers a frame waits for. Off without the line. An invalid line sets
       nav_behind_bad_line; the boot refuses. */
    O2nPatch nav_behind_at;
    bool nav_behind;
    uint32_t nav_behind_bad_line;
    /* keep_targets = <module>+0x<offset> 0x<word there> (P3R fork, sf271; o2n/rtpool.h): the engine's FRenderTargetPool::FreeUnusedResources, which does nothing while
       the pause menu is open. Off without the line. An invalid line sets keep_targets_bad_line; the boot refuses. */
    O2nPatch keep_targets_at;
    bool keep_targets;
    uint32_t keep_targets_bad_line;
    /* cheats = <module>+0x<offset> 0x<word there> (P3R fork, 7.32; o2n/cheats.h): what tells the game how much experience its difficulty gives; the port menu's page Cheats. No page
       without the line. An invalid line sets cheats_bad_line; the boot refuses. */
    O2nPatch cheats_at;
    bool cheats;
    uint32_t cheats_bad_line;
    /* objects = <module>+0x<offset> 0x<word there> (P3R fork, 7.32; o2n/objects.h): the end of loading a thing of the engine's. Mods may change the game's tables there. Without the line
       they do not. An invalid line sets objects_bad_line; the boot refuses. */
    O2nPatch objects_at;
    bool objects;
    uint32_t objects_bad_line;
    /* targets_floor = <module>+0x<offset> 0x<word there> (P3R fork, sf440; o2n/rtpool.h): the engine's FSceneRenderTargets::ComputeDesiredSize, whose answer is not less than
       1280 x 720. Off without the line. An invalid line sets targets_floor_bad_line; the boot refuses. */
    O2nPatch targets_floor_at;
    bool targets_floor;
    uint32_t targets_floor_bad_line;
    /* camera_step = <module>+0x<offset> 0x<word there> [the same once or twice more] (P3R fork, sf261, sf262, sf273; o2n/camstep.h): the function that moves the
       game's free camera once a frame, the one that lets the hero walk by the stick and the one that reads both sticks, wrapped, so that the port menu's Controls row can take the game's
       own waits and dead zones out of them. Off without the line. An invalid line sets camera_step_bad_line; the boot refuses. */
    O2nPatch camera_step_at[3];
    uint32_t camera_step; /* how many of them */
    uint32_t camera_step_bad_line;
    /* tiled_data = init | use (P3R fork, sf192; o2n/latedata.h, notes/late_data): when data a texture is made over are put from the
       Switch 2's order into the Switch 1's: when it is made, or when something first reads what the GPU has not written since (P3R fills
       every texture by GPU copies: never). init by default. An invalid line sets tiled_data_bad_line; the boot refuses. */
    uint32_t tiled_data;
    uint32_t tiled_data_bad_line;
    /* gpu_menu_blur = off | on | loaded (P3R fork, sf187; runtime/nvn_post.c, notes/menu_blur): the pause menu's two blurs of the
       water's movie are drawn only in the tiles of 16 x 16 pixels that can come out other than zero; the same picture (it borrows
       gpu_taau3's memory as gpu_box_blur does). loaded: off until a test sets g_o2n_veil_on. Off by default. An invalid line sets
       menu_blur_bad_line; the boot refuses. */
    uint32_t menu_blur;
    uint32_t menu_blur_bad_line;
    /* gpu_unseen = off | on | loaded (P3R fork, sf265; runtime/nvn_dk.c us_*, notes/unseen): work whose picture nothing shows is left
       out: the main view's way from the anti-aliasing to the window where it drew nothing and the pause menu's background covers it, and a
       picture of another scene that nothing has read for a while. The same picture. loaded: off until a test sets g_o2n_us_on (bits: 1, 2).
       Off by default. An invalid line sets unseen_bad_line; the boot refuses. */
    uint32_t unseen;
    uint32_t unseen_bad_line;
    /* gpu_ui_even = off | on | loaded (P3R fork, sf279; runtime/nvn_dk.c uie_*, o2n/uimove.h): with gpu_framegen the interface moves at every
       picture, like the world: what moved since the last frame is drawn half way into the picture that is seen first. loaded: off until a test
       sets g_o2n_ui_even. Off by default. An invalid line sets ui_even_bad_line; the boot refuses. */
    uint32_t ui_even;
    uint32_t ui_even_bad_line;
    /* gpu_fig_even = off | on | loaded (sf363, sf528; runtime/figtwice.h): the figure drawn beside a battle's lists goes at the pace of the pictures as well; it needs gpu_framegen and gpu_ui_even. */
    uint32_t fig_even, fig_even_bad_line;
    /* gpu_skin_cull = off | on | loaded (P3R fork, sf296; runtime/skincull.h, nvn_dk.c skin_*, notes/lean/skin): a draw with bones that
       lies wholly outside its view or shadow map (every bone's box beyond one side plane) is not sent. The same picture. Needs gpu_lod loaded or
       on, whose table says what its vertex shader does. loaded: off until a test sets g_o2n_skin_on. Off by default. An invalid line sets
       skin_cull_bad_line; the boot refuses. */
    uint32_t skin_cull;
    uint32_t skin_cull_bad_line;
    /* gpu_lamp_keep = off | on | loaded | check (P3R fork; runtime/lampkeep.h, nvn_dk.c lkp_*, notes/lean/lamps): the engine clears a lamp's shadow map and copies the kept
       one over it each frame (0.15 ms a flat map, 0.5 a cube). The target still holds it, but for what the casters of the last time drew: their pixel shaders mark the 32x32 tiles they
       draw into, and only those are put back. The same picture. Needs the marking twins in the fix pack (0x1a3b, 0x1a3c). on: flat maps; loaded: off until a test sets
       g_o2n_lamp_on (bits: 1 flat maps, 2 cubes, 4 one copy in eight read back and compared with the kept map); check: all three. Not beside gpu_shadow_copy. Off by default. An invalid line sets lamp_keep_bad_line; the boot refuses. */
    uint32_t lamp_keep;
    uint32_t lamp_keep_bad_line;
    /* gpu_shader_warm = off | on (P3R fork, sf323; runtime/nvn_dk.c wm_*): the shaders on shaders-warm.txt, what earlier runs loaded, are read at the start in the order they lie on the card and made
       a few with every present, so that no scene waits for them. Some 15 MB. Off by default. An invalid line sets shader_warm_bad_line; the boot refuses. */
    bool shader_warm;
    bool shader_warm_blank; /* (sf454) blank, a test's: as on the first evening: no list is read, none is written */
    uint32_t shader_warm_bad_line;
    /* gpu_lean = off | on | loaded (P3R fork, sf327; runtime/nvn_dk.c k_lean, notes/lean/tartarus): pairs of a vertex and a pixel shader that stand in for the game's while the words they were made
       for stand in the draw's buffers: the dungeon's fog and dust. The same picture. Needs the pairs in the fix pack. loaded: off until a test sets g_o2n_ln_on. Off by default. An invalid line
       sets lean_bad_line; the boot refuses. */
    uint32_t lean;
    uint32_t lean_bad_line;
    /* gpu_sun_late = off | on | loaded (P3R fork, sf320; runtime/nvn_dk.c hc_*, notes/lean/sunlate): while the sun's light adds nothing anywhere, the leaves
       among the moving casters of its map are put by, the light is asked for over the map without them, and they are drawn only if it would add something then. Needs
       gpu_sun_cache and gpu_sun_ask. loaded: off until a test sets g_o2n_hc_on. Off by default. An invalid line sets sun_late_bad_line; the boot refuses. */
    uint32_t sun_late;
    uint32_t sun_late_bad_line;
    /* gpu_late_prepass = off | on | loaded (P3R fork, sf316; runtime/nvn_dk.c lp_*, notes/lean/late): draws of the depth prepass that left nothing in the
       last frame known wait until the pass is over and go out under what their boxes say against the depth of the others. Needs gpu_box_ask on or loaded and
       gpu_cond_skip = ... prepass. loaded: off until a test sets g_o2n_lp_on. Off by default. An invalid line sets late_prepass_bad_line; the boot refuses. */
    uint32_t late_prepass;
    uint32_t late_prepass_bad_line;
    /* gpu_box_ask = off | on | loaded (P3R fork, sf315; runtime/boxcull.h, notes/lean/boxes): the G-buffer's draws of unmoving meshes that passed
       nothing in the last frame known are asked for with their boxes against the depth prepass, on the GPU, and go out under the answer. Needs gpu_lod loaded or
       on (its table of vertex shaders) and gpu_cond_skip. loaded: off until a test sets g_o2n_boxc_on. Off by default. An invalid line sets box_ask_bad_line;
       the boot refuses. */
    uint32_t box_ask;
    uint32_t box_ask_bad_line;
    /* gpu_volumes = off | on | loaded | count (P3R fork, sf312; runtime/nvn_dk.c vn_*, notes/lean/volumes): the volumes of light for see-through
       things are filled only in frames in which something could read them, which the records behind the fill say. shaders.tex3d next to the pack.
       loaded: off until a test sets g_o2n_vn_on; count: nothing is left out, and readers that were not foreseen are counted. Off by default. An invalid
       line sets volumes_bad_line; the boot refuses. */
    uint32_t volumes;
    uint32_t volumes_bad_line;
    /* gpu_sun_ask = off | on | loaded | count (P3R fork, sf311; runtime/nvn_dk.c sa_*, notes/sun_ask): where the sun lit nothing in the last frame
       counted (gpu_sun_gate), a pass of a quarter of the pixels asks behind its shadow projections whether it lights any pixel now, and its light, a
       draw over the whole screen, goes out under the answer. Needs gpu_sun_cache or gpu_sun_cull (the module), gpu_sun_gate and gpu_cond_skip. loaded: off
       until a test sets g_o2n_sa_on; count: the light is drawn and compared with the answer. Off by default. An invalid line sets sun_ask_bad_line; the
       boot refuses. */
    uint32_t sun_ask;
    uint32_t sun_ask_bad_line;
    /* gpu_fs_mat = off | on | loaded (P3R fork, sf307; runtime/fsmat.h, notes/lean/patterns): a draw whose material's constants and one-texel
       textures stand as a variant of its pixel shader was folded for goes out through that variant: less to work out, the same colours to the bit.
       shaders.mats next to the pack, the variants in the fix pack. loaded: off until a test sets g_o2n_mat_on. Off by default. An invalid line sets
       fs_mat_bad_line; the boot refuses. */
    uint32_t fs_mat;
    uint32_t fs_mat_bad_line;
    /* gpu_lights = off | on | loaded (P3R fork, sf332; notes/lean/lights): the game's lamps, sun and sky carry the light of every shading model there is, though no scene seen uses more than plain
       surfaces: 51 to 73 registers where 22 to 37 do. While nothing with another model is in the frame's G-buffer, they go out through short modules, the same pixels to the bit. Its rows stand in
       shaders.mats (needs gpu_fs_mat). loaded: off until a test sets g_o2n_lt_on. Off by default. An invalid line sets lights_bad_line; the boot refuses. */
    uint32_t lights;
    uint32_t lights_bad_line;
    /* gpu_portrait = off | on | loaded (P3R fork, sf349; notes/lean/faces): a talking portrait, its shadow and the two quads of the banner behind the clock are drawn in pieces, by scissor: only where their textures hold anything (a mask
       a texture, made by a pass of our own when it is first seen), the shadow not where the portrait covers it, each piece through the shortest shader that has all it needs. The game's shaders work the whole of every quad out, 2.6 to 2.9 ms in a
       dialogue. The same pixels to the bit; the game's draw goes out as ever while a mask or a shader is not there, and when anything about it is not as known. The short shaders (17 keys, fac0... to fac9...) stand in the pack: without them the
       pieces are drawn by the game's own. In a speech window gpu_alpha_scissor also follows the part of the picture whose alpha the window wipes. loaded: off until a test sets g_o2n_pt_on (1 the pieces, 2 the short shaders, 4 the banner, 8 the
       speech window). Off by default. An invalid line sets portrait_bad_line; the boot refuses. */
    uint32_t portrait;
    uint32_t portrait_bad_line;
    /* gpu_lamp_join = off | on | loaded (P3R fork; runtime/lampjoin.h, notes/lean/lights): a lamp that throws a shadow is five passes, its shadow mask cleared, a volume in the stencil, the shadow
       map read into the mask, perhaps a light function over that, and the light that reads the mask back. While the frame's G-buffer holds plain surfaces only, the light reads the shadow map (and the light
       function's picture) itself and the other passes go away (they took 0.97 ms in the school's corridor, 0.82 in Tartarus, 0.4 to 0.5 in a battle; the light takes a part of that upon itself), the same
       pixels to the bit. And where the directional light is for people alone (the dormitory's lounge), its shadow projections (0.53 ms) ask for people first. Whatever does not fit goes out as the game has
       it. Needs gpu_lights and gpu_fs_mat (on or loaded: their rows and the watch over the G-buffer) and gpu_quad_clear; the modules fab1, fac1, fad1 and fae2 are in the fix pack. loaded: off until a test
       sets g_o2n_lj_on. Off by default. An invalid line sets lamp_join_bad_line; the boot refuses. */
    uint32_t lamp_join;
    uint32_t lamp_join_bad_line;
    /* gpu_menu_lean = off | on | loaded (P3R fork, sf528; runtime/menulean.h, nvn_menu.c, notes/lean/pages): the pause menu's pages (25 to 28 ms of the card, of which the world behind them has none: it is hidden) without what repeats
       itself, what nobody sees and what several passes over the whole screen do one after the other: the hidden view left out behind the field's own signs too; the water behind every page in one pass instead of eight; the hero over it with the
       copy he goes over; his blur, of which only the alpha is kept, with one read of nine; the page's soft edge only where he stands; the light on the water, the same on every frame of a page, kept in a picture (4 MiB, 32 bit float); of the
       picture taken of him the five surfaces nobody reads, the half-size one nobody reads and a pass for the alpha alone; a grading table for each kind of picture (with gpu_lut_keep); the photograph in the menu's two colours, kept; and the half-size
       pictures and the histogram of the hidden, black view. The same bytes in every picture; whatever is not as
       it always was goes out as the game has it. The pixel shaders e1a0... to e1a5... stand in the fix pack; without one of them its draw stays the game's. Needs gpu_unseen (it tells the pictures apart); what it keeps (light, paper, histogram, tables) needs gpu_lut_keep, whose watch over memory tells it what is written. loaded: off until a
       test sets g_o2n_ml_on (a bit each, menulean.h). Off by default. An invalid line sets menu_lean_bad_line; the boot refuses. */
    uint32_t menu_lean;
    uint32_t menu_lean_bad_line;
    /* gpu_marks = off | on | loaded | count (P3R fork, sf337; notes/lean/marks): the engine draws every person a second time, into a depth and stencil of their own, so that the outline pass can
       ask whether what is seen is a person. Their G-buffer draw can say so by itself, in a bit of the scene's stencil that nobody uses there: the second draws are held back and go out only where somebody
       needs them (a sign behind a wall with a person in front of it). The same picture. count: everybody is drawn and the two answers are compared. Needs the joined outline (gpu_joined), gpu_cond_skip,
       gpu_dither_skip and gpu_bind_cache. loaded: off until a test sets g_o2n_mk_on. Off by default. An invalid line sets marks_bad_line; the boot refuses. */
    uint32_t marks;
    uint32_t marks_bad_line;
    /* gpu_own_compression = off | on | 1 to 15 (P3R fork, sf294; runtime/nvn_taau.c ta_layout, nvn_dk.c win_init): the GPU packs what is drawn into
       the runtime's own pictures, as gpu_compression has it for the game's, and unpacks it wherever it is read: fewer bytes to and from memory,
       the same picture. Bits: 1 the interface's layers beside a picture ahead of time, 2 the upscaler's pictures, 4 the world behind people, 8 the
       window's pictures (unpacked before the display gets them). Off by default. An invalid line sets own_comp_bad_line; the boot refuses. */
    uint32_t own_comp;
    uint32_t own_comp_bad_line;
    /* gpu_own_lean = off | on | loaded (P3R fork, sf346; runtime/nvn_taau.c ow_*, ownlean.h, notes/upscaler/own): the runtime's own passes, the upscaler's two, those of a picture ahead of time and the world behind people,
       go through shorter modules: numbers out of the uniform block instead of an instruction each, no clamps to the view where none does anything, whose way a texel goes worked out once. The same pictures to the bit; the old modules stay
       and draw the rims, where a read has to stop at the view's edge. off: nothing is loaded. loaded: off until a test sets g_o2n_ow_on (bits: 1 the upscaler's second pass, 2 its first, 4 a picture ahead of time but for its last pass,
       8 that, 16 the world behind people). Off by default. An invalid line sets own_lean_bad_line; the boot refuses. */
    uint32_t own_lean;
    uint32_t own_lean_bad_line;
    /* gpu_plate = off | on | loaded (P3R fork, sf278; runtime/nvn_taau.c pl_*, notes/upscaler/plate): what the picture last showed of
       the world where somebody stands in front of it now is kept and moved on with the camera, so that the ground beside whoever moves has a past
       when it comes out again: the upscaler goes on from it (it had one frame's samples there, jagged), and a made picture shows it (it had
       nothing). With gpu_taau3 slim and its calm picture. loaded: off until a test sets g_o2n_plate_on. Off by default. An invalid line sets
       plate_bad_line; the boot refuses. */
    uint32_t plate;
    uint32_t plate_bad_line;
    /* gpu_early_z = off | on | loaded (P3R fork, sf172; runtime/nvn_dk.c ez_*, notes/early_z): draws whose pixel shader can
       leave pixels out (discard). The GPU tests the depth of such a draw only after its shader has run, so a pixel hidden behind
       something is worked out in full. With it the test comes first where nothing can be left out (the people's fade at or above its
       threshold), and leaves, fences and hair go out in two steps: their outline and depth through a short shader, then the game's
       shader only where that outline is what is seen. The picture is the same. Needs shaders.earlyz next to the shader pack and the
       short shaders in the fix pack. loaded: off until a test sets g_o2n_ez_on (bits: 1 the fade, 2 draws that write no depth, 4 the
       two steps). Off by default. An invalid line sets early_z_bad_line; the boot refuses. */
    uint32_t early_z;
    uint32_t early_z_bad_line;
    /* gpu_zcull_keep = off | on | loaded (P3R fork, sf180; o2n/zcull.h, runtime/nvn_zcull.c): the GPU's coarse depth is stored when
       the depth target changes and loaded when it comes back, and its direction set again, as the console's driver does for the
       game's SaveZCullData and RestoreZCullData: the scene's was lost at every change to a shadow map or the custom depth and back.
       No pixel changes. loaded: off until a test sets g_o2n_zc_on (1 the direction, 2 store and load, 3 both). Off by default. An
       invalid line sets zcull_keep_bad_line; the boot refuses. */
    uint32_t zcull_keep;
    uint32_t zcull_keep_bad_line;
    /* gpu_lod = off | on | loaded (P3R fork, sf173; runtime/nvn_lod.c, nvn_dk.c lod_*, notes/pixel_geometry): geometry by the
       pixels it is drawn into. The game draws every mesh with the triangles of a machine with several times our pixels, most of them
       smaller than a pixel. With it a draw takes, from shaders.lod next to the shader pack, the index list with the fewest triangles
       whose picture cannot be told from the full mesh's at the size it is drawn (compared on the PC from eight sides), for each object,
       each part of a large mesh and each plant by itself, and leaves out what lies outside the view. The vertices stay the game's own.
       People, faces and effects are not in the pack. loaded: off until a test sets g_o2n_lod_on (bits: 1 objects in views, 2 in shadow
       maps, 4 plants in views, 8 in shadow maps, 16 what is outside the view is left out). Off by default. An invalid line sets
       lod_bad_line; the boot refuses. */
    uint32_t lod;
    uint32_t lod_bad_line;
    /* gpu_inst_prefetch = off | on (P3R fork, sf173): the GPU's shader instruction prefetch (3D method 0x365), which the driver leaves
       off; measured in exp319: 0.1 to 0.45 ms of GPU time a frame less at the map, at Port Island and in the corridor. Off by default.
       An invalid line sets inst_prefetch_bad_line; the boot refuses. */
    uint32_t inst_prefetch;
    uint32_t inst_prefetch_bad_line;
    /* addon = <number> <file name>, a line for each (P3R fork, sf364; o2n/addons.h): the add-on contents the game is told it has, numbers 1 to 65535, 32 lines at most, no number twice. An invalid line sets addons_bad_line; the boot refuses. */
    O2nAddon addons[O2N_ADDONS_MOST];
    uint32_t addons_n, addons_bad_line;
    /* gpu_sun_cache = off | on | loaded | probe, then <module>+0x<offset> 0x<word there> (P3R fork, sf164, sf165;
       runtime/suncache.c, notes/sun_cache): the shadows of what never moves, kept between frames. The engine draws every
       caster into the sun's two cascades each frame; with it only those that move, are new, or lie in what a step of the
       cascade uncovers. The place is the engine's FProjectedShadowInfo::SetupMeshDrawCommandsForShadowDepth. 8 MiB of memory.
       loaded sets it up and leaves it off until a test sets g_o2n_sunc_on (1 on; 2, 3 check it against every caster drawn);
       probe changes nothing and records the engine's caster lists once a test sets g_o2n_sunp_go. With another word there the
       feature stays off and the log says so. Off by default. An invalid line sets sun_cache_bad_line; the boot refuses. */
    uint32_t sun_cache;
    O2nPatch sun_cache_at;
    uint32_t sun_cache_bad_line;
    /* gpu_sun_cull = off | on | loaded, then <module>+0x<offset> 0x<word there> 0x<offset of a table> (P3R fork, sf167;
       runtime/suncache.c): with gpu_sun_cache, moving casters the sun cannot see (under a roof) are left out of its shadow map,
       which comes out the same. The place is the engine's FProjectedShadowInfo::GatherDynamicMeshElements, the table the virtual
       functions of FSkeletalMeshSceneProxy in the same module. loaded: off until a test sets g_o2n_sunc_cull (1 on; 2 draws the
       hidden ones only and counts what they pass). Off by default. An invalid line sets sun_cull_bad_line; the boot refuses. */
    uint32_t sun_cull;
    O2nPatch sun_cull_at;
    uint64_t sun_cull_table;
    uint32_t sun_cull_bad_line;
    /* gpu_taau3_defade = off | on | loaded | auto | exact (P3R fork, sf121; notes): one pass before v3's pass 1 that
       turns the game's fade pattern (people close to the camera) into an even see-through; its module is <game dir>/
       upscaler/defade.dksh. loaded sets it up but leaves it off until a test switches g_o2n_defade_on. auto (sf122, msg
       #1153; exp239 priced the pass at 0.72 ms) runs it only in frames whose depth prepass had a draw with the fade pattern
       (gpu_dither_skip reads the fade) and in the 3 frames after the last one, so the history never sees a pattern frame
       right after a clean one; without gpu_dither_skip it runs as on. exact (sf214; needs gpu_dither_skip): each fading draw of the
       scene's depth pass goes out a second time without the pattern, into a target of its own, and one pass turns the pattern into the exact
       mix of the surface and what is behind it, with one depth and one motion for both (notes/fade/README.md); its two modules are
       built in. Off by default. An invalid line sets taau3_defade_bad_line; the boot refuses. */
    uint32_t taau3_defade;
    uint32_t taau3_defade_bad_line;
    /* gpu_sun_gate = off | count | on | sparse (P3R fork, sf124; sparse sf125; notes/sun_gate/README.md): the sun's light draw
       (pixel shader 39b62a40972f6449, one a frame) goes out through <game dir>/upscaler/sun_bg.dksh, the play variant with a
       discard where the pixel adds nothing, between two samples-passed reports: the pixels the sun lights. on: the gate
       (port_menu.c) takes the steps of gpu_sun_gate_steps one by one while that count stays 0, and puts the play values
       back at once when it is not; count: worked out and logged, nothing written. sparse (sf125, the README's step two):
       on, and while a step is in force the sun's light and both its cascade projections look at a sixteenth of the
       pixels a frame (upscaler/sun_bs.dksh, upscaler/sun_ps.dksh), the rest of the frame as it is. Off by default. An
       invalid line sets sun_gate_bad_line; the boot refuses. */
    uint32_t sun_gate;
    uint32_t sun_gate_bad_line;
    /* gpu_sun_gate_steps = <threshold>[/<cascades>] ... (sf124): up to O2N_SUN_GATE_STEPS steps in order, each
       r.Shadow.RadiusThreshold (0 to 1) and, after a slash, r.Shadow.CSM.MaxCascades (1 to 4; none: the play value).
       Default 0.06 0.10 0.15 0.15/1: RadiusThreshold also thins the lamps' maps, which the count cannot see, and 0.25
       took the lamp shadow of the room's chair (exp254) while 0.15 kept it; one cascade (the sun's alone, so the count
       sees what it lets through) comes last. exp242c's corridor: 0.15 + one cascade 38.7 ms against 42.4 as now. An
       invalid line sets sun_gate_steps_bad_line; the boot refuses. */
    uint32_t sun_gate_n;
    float sun_gate_rt[O2N_SUN_GATE_STEPS];
    int32_t sun_gate_casc[O2N_SUN_GATE_STEPS];
    uint32_t sun_gate_steps_bad_line;
    /* gpu_sun_gate_px = <pixels> (sf124): a frame whose count is at most this still counts as dark (0 to 65536; default 0:
       any lit pixel puts the play values back). For a count that never quite reaches 0 where nothing is lit (the count
       run's window line shows how its frames spread). An invalid line sets sun_gate_px_bad_line; the boot refuses. */
    uint32_t sun_gate_px;
    uint32_t sun_gate_px_bad_line;
    /* gpu_bench = off | fp16 (P3R fork, sf74; notes): fp16 draws the notes' FFMA and HFMA2 pixel
       shaders in turns over 896x504 once, right after the device comes up, and logs their GPU times (nvn_bench.c
       o2n_nvn_bench_fp16): does this GPU run paired 16-bit FMAs at full rate? Off by default. An invalid line sets
       gpu_bench_bad_line; the boot refuses. */
    uint32_t gpu_bench;
    uint32_t gpu_bench_bad_line;
    /* gpu_ring_mib = <4..16> (P3R fork, sf76): the first queue's command ring in MiB (0 or no line: 16, as before).
       A frame uses 1 to 3.3 MiB of command memory in P3R (exp196), so 8 gives back 8 MiB of the runtime's GPU
       memory; the frame pacing report's "other submits waited for command memory" shows whether it is too small.
       An invalid line sets ring_mib_bad_line; the boot refuses. */
    uint32_t ring_mib;
    uint32_t ring_mib_bad_line;
    /* gpu_burst = <frames 2..8> (P3R fork, sf80; notes: a player sees the picture "quite pixelated
       in motion"): once the route pokes the runtime's g_o2n_burst_go to nonzero (sys-botbase pokeMain), the next
       <frames> presented window textures are copied 1:1 and written as burst-<k>-<i>.bmp into the log folder, one
       after another. The copies are held in GPU memory (3.5 MiB each at 1280x720) and given back once written. A
       MEASUREMENT for test runs. 0 or no line: off. An invalid line sets burst_bad_line; the boot refuses. */
    uint32_t burst;
    uint32_t burst_bad_line;
    /* gpu_fs_ubo = off | on | alternate (P3R fork, sf81; notes): shaders.fsplit lines with a uniform
       buffer (<ps> <c1> 0 <ubo> <sb> <bytes> <fb>) go out through c1 with the game shader's storage buffer at deko3d
       binding sb bound as uniform buffer ubo too, so c1 reads those constants without global loads (the sky light
       b6e377d0's 112 bytes of SkyIrradianceEnvironmentMap: du). When the buffer is missing, not 256-byte aligned or
       too small, and with the setting off, such a line goes out through its fallback fb (version d). alternate takes
       turns by frame pacing summary. Off by default. An invalid line sets fs_ubo_bad_line; the boot refuses. */
    uint32_t fs_ubo;
    uint32_t fs_ubo_bad_line;
    /* gpu_slist = off | on | alternate (P3R fork, sf83; notes; a tiny picture change, a MEASUREMENT
       until its pictures pass): indexed draws into shadow maps only (no colour target, a 0x34 depth target)
       whose index data is one of shaders.slist's (next to the pack: workshop/ilist_pack.py from notes/lod/lists_shadow)
       go out with the notes' thinner list: s1 for 512-pixel maps, s2 for the 2048x1024 cascades and 256-pixel maps.
       The G-buffer, the depth pass and velocity never take them. It goes before gpu_ilist's lists and works with them.
       alternate takes turns by frame pacing summary. Off by default. An invalid line sets slist_bad_line; the boot
       refuses. */
    uint32_t slist;
    uint32_t slist_bad_line;
    /* gpu_present_nearest = off | on | alternate (P3R fork, sf102): the present's copy with the nearest filter where the
       picture and the screen's image are the same size (the same pixels). An invalid line sets
       present_nearest_bad_line; the boot refuses. */
    uint32_t present_nearest;
    uint32_t present_nearest_bad_line;
    /* gpu_vs_set = off | on | alternate (P3R fork, sf99, sf101): the rows of shaders.vsprobe in group 3 and the versions
       of the other rows' variants in its seventh and eighth columns (with gpu_vs_probe on); on without a line. An invalid line sets vs_set_bad_line; the boot refuses. */
    uint32_t vs_set;
    bool vs_set_given;
    uint32_t vs_set_bad_line;
    /* gpu_fs_set = off | a | b | cycle (P3R fork, sf98; note #1056/#1057): exact variants of pixel shaders
       in two sets, from shaders.fsset next to the pack; cycle: none, a, b, one after another with each frame pacing
       summary. A draw takes one only while its storage buffers start at multiples of 16. An invalid line sets
       fs_set_bad_line; the boot refuses. */
    uint32_t fs_set;
    uint32_t fs_set_bad_line;
    /* gpu_equal_bias = off | on | alternate (P3R fork, sf97): gpu_velocity_bias's bias for the G-buffer's and the scene
       colour's draws that test "near or equal" and write no depth (a test: do pixels fail there as well?). An invalid
       line sets equal_bias_bad_line; the boot refuses. */
    uint32_t equal_bias;
    uint32_t equal_bias_bad_line;
    /* gpu_split_idle = off | on | alternate | only | only_alternate (P3R fork, sf96, sf100): a submit's replay hands its
       commands to the GPU not only after 0.5 ms and then every 1.5 ms, but as soon as the GPU has run dry (with at least
       0.1 ms of replay to give); only: then alone, not by the clock (each hand-over ends a list, and the GPU's pipeline
       drains there); only_alternate: by turns with the clock.
       Changes when work starts, not what it is. An invalid line sets split_idle_bad_line; the boot refuses. */
    uint32_t split_idle;
    uint32_t split_idle_bad_line;
    /* fps_adaptive_down = <ms 33.4..60> (P3R fork, sf95): fps_adaptive goes down only when the frames' mean need over the
       last 64 is longer than this; 0 or no line: when 8 of the last 32 miss the interval. 38.5: a scene that comes to
       26 or more frames a second keeps the higher rate. An invalid line sets fps_adaptive_down_bad_line; the boot
       refuses. */
    uint32_t fps_adaptive_down_us;
    uint32_t fps_adaptive_down_bad_line;
    /* engine_slack = <offset in main> <least ms> <most ms> [alternate] (P3R fork, sf105; nvn.c es_step): UE 4.27's frame
       pacing for low input latency (r.GTSyncType 2, rhi.SyncSlackMS, 10 in P3R). The engine starts the game thread only
       2 intervals - 4.5 ms - 33.3 ms + slack before the frame's own present is due; a frame that takes longer from its
       start to its present never gets its flip in time, every start comes from the tracker's timeout, 1.02 x 33.33 =
       34.0 ms, and the game runs at 29.4 frames a second whatever the GPU needs (exp223, the school: 29.41 with 10 ms,
       30.00 with 33.3). The runtime writes the setting, as small as keeps the presents some 5 ms before their slots, between
       the least and the most. The offset is that of the pointer to the setting's data (main's load address = 0;
       P3R's a57fix main: 0x89230f8). alternate: the rule and the game's own value by turns with the frame pacing
       summary. No line: the game's value stays. An invalid line sets engine_slack_bad_line; the boot refuses. */
    uint64_t engine_slack_at;
    /* port_menu = off | on (P3R fork, sf108; runtime/port_menu.c): + and - together open the port's own menu over the stopped
       game. Off without the line. An invalid line sets port_menu_bad_line; the boot refuses. */
    bool port_menu;
    uint32_t port_menu_bad_line;
    /* screen_meter = off | on (P3R fork, sf106, sf192; o2n/screentime.h; a MEASUREMENT): the display's refreshes, when every picture was
       handed over and shown by the system's own book, the engine's step and the end of every frame on the GPU, in rings for reads from
       the PC (tools/hitch/show.py). An invalid line sets screen_meter_bad_line; the boot refuses. */
    bool screen_meter;
    uint32_t screen_meter_bad_line;
    uint32_t engine_slack_us[2];
    bool engine_slack_alt;
    uint32_t engine_slack_bad_line;
    /* engine_sync = <offset in main> (P3R fork, sf129; nvn.c es_sync_step; note #1227, #1233): UE 4.27's
       r.GTSyncType, what the game thread waits for at the end of a frame: 2 (P3R's own) the swap chain's flip, which
       engine_slack paces, 0 the render thread only. exp263, the corridor stand without the limiter: 0 takes the gap
       between the game's submits from 3.4 to 2.0 ms a frame and the frame from 43.4 to 41.9 ms at the same GPU busy; 1
       (the RHI thread) changes nothing. Its price: the game thread may begin the next frame while the GPU still works on
       this one, a frame more between input and picture. So the runtime writes 0 only while engine_slack sits at its most
       and presents still come late (ES_WINDOW presents in a row), and the game's own value back after a window of
       presents with ES_HIGH_US to spare; a step back that fails soon doubles the wait for the next. Needs engine_slack.
       The offset is that of the pointer to the setting's data in the a57fix main (P3R: 0x892cce0 = main.elf's 0x84b1ce0
       + the stub area's 0x47b000; main.elf's own value finds nothing, exp256). No
       line: the game's value stays. An invalid line sets engine_sync_bad_line; the boot refuses. */
    uint64_t engine_sync_at;
    uint32_t engine_sync_bad_line;
    /* texture_pool = <offset> <offset> <offset> <least MB> <most MB> <spare MB> (P3R fork, sf180; runtime/texpool.c): UE
       4.27's r.Streaming.PoolSize follows the memory that is free: the textures' memory now plus what the game could still
       take less the spare, between the least and the most. The game keeps some 700 MB of textures that never stream (its
       pause menu, the party's costumes) and the pool counts them, so at the 760 this console was given walls, floors and
       doors stayed at their smallest levels; how much more fits depends on the place. The offsets are in main (its load
       address = 0): of the pointer to the setting's data (P3R's a57fix main: 0x8a715e0), of the game's page cache object
       (0x7e479c0: +0x20 what it may still map, +0x28 what it has mapped and does not use), of the pointer to the engine's
       count of texture memory in KB (0x7d2d388). No line: the game's value stays. An invalid line sets
       texture_pool_bad_line; the boot refuses. */
    uint64_t texture_pool_at[3];
    uint32_t texture_pool_mb[3];
    uint32_t texture_pool_bad_line;
    /* texture_boost = <offset> <per cent> (P3R fork, sf527; runtime/texpool.c): the engine's r.Streaming.Boost. Its streamer
       reckons how large a texture has to be with the width of the view the game draws, 704 to 950 pixels, and knows nothing
       of the upscaler behind it. The offset is of the pointer to the setting's data (P3R's a57fix main: 0x8a71568); 100 to
       1600. Only with texture_pool. */
    uint64_t texture_boost_at;
    uint32_t texture_boost_pct;
    uint32_t texture_boost_bad_line;
    /* fast_unlock, fast_unpack = <module>+0x<offset> 0x<word there> (P3R fork, sf544; o2n/unpack.h): the engine's functions that unlock and unpack a block of its files, wrapped: the processor's own
       instructions for the first, libdeflate for the second. Off without the line. An invalid line sets unpack_bad_line; the boot refuses. */
    O2nPatch unpack_at[2];
    bool unpack[2];
    uint32_t unpack_bad_line;
    /* shader_stubs = <module>+0x<offset> 0x<word there> 0x<offset> 0x<offset> (P3R fork, 7.32; o2n/stubs.h): the engine's function that reads the shader code of a material (FShaderMapResourceCode::Serialize), and in the same module its
       two for memory (FMemory::Malloc, FMemory::Free). The Switch 2's code then does not stay in memory. Needs fast_unpack and shaders.stub. Off without the line. An invalid line sets stubs_bad_line; the boot refuses. */
    O2nPatch stubs_at;
    uint32_t stubs_memory[2];
    bool stubs;
    uint32_t stubs_bad_line;
    /* fast_loads = <offset> <offset> (P3R fork, sf540; o2n/loadfast.h): while the game loads a place behind a filled screen, the world is not drawn, the frames wait for nothing, the engine gets all the time it
       wants for what has been read, and the console is in its own fast-loading mode (as the engine asks for it at the start). The offsets are in main (its load address = 0): of the engine's function (P3R's
       a57fix main: 0x1ca2424), of the first of its time limits (0x7d56c08). Only with texture_pool; the undrawn world only with menu_hold. No line: as the engine has it. An invalid line sets
       fast_loads_bad_line; the boot refuses. */
    uint64_t fast_loads_at[2];
    uint32_t fast_loads_bad_line;
    /* page_cache = off | on <module>+0x<offset> 0x<word there> 0x<offset> <MiB> (P3R fork, sf181; o2n/pagecache.h): the
       game's allocator keeps the pages it has freed until its budget is used up, and the budget knows nothing of what the
       runtime takes: after an hour the process had 2 MiB left beside 500 MiB of unused pages (exp322, exp323). With this
       on, unused pages go back whenever the process would be left with less than the MiB named. The places: the function
       that makes room before pages are mapped (P3R's a57fix main: main+0x1cb53a0 0xf9401008), the one that gives unused
       pages back (0x1cb56c0). Off by default. An invalid line sets page_cache_bad_line; the boot refuses. */
    uint32_t page_cache;
    O2nPatch page_cache_at;
    uint64_t page_cache_evict;
    uint32_t page_cache_keep;
    uint32_t page_cache_bad_line;
    /* anim_work = off | loaded | on (P3R fork, sf328; o2n/animwork.h): the workers' part of the animation with less copying and nothing worked out twice; the same bits. Needs anim_fast loaded or
       on. game_fast = off | loaded | on (sf328; o2n/gamefast.h): the game thread's own dearest functions with fewer instructions, the script interpreter among them; the same bits. loaded: in
       place, all switched off until poked. Off by default. An invalid line sets ..._bad_line; the boot refuses. */
    uint32_t anim_work, game_fast;
    uint32_t anim_work_bad_line, game_fast_bad_line;
    /* res_rule = off | on | loaded (sf361; o2n/resrule.h): the size of the view by the port's own rule and not the engine's; it needs dynamic resolution and the frames' time stamps (gpu_taau3). loaded: in, off until poked (g_o2n_rr_on). */
    uint32_t res_rule, res_rule_bad_line;
    /* menu_hold = off | on | loaded (P3R fork, sf528; o2n/menuhold.h): the pause menu without the world behind it. The game hides the field while the menu is open and shows one picture of it, but the engine
       renders the empty main view every frame all the same: 2.1 ms of the render thread, 1.7 to 5 of the GPU, for a black picture under the menu's background. With this it is left out once it has been
       empty for four seconds, and rendered again at least one frame before the field comes back. And the open menu runs at 60 frames a second where it can hold them, else at an even 30. Needs rt_chain, gpu_unseen
       and pacing (on or loaded). loaded: hooks in place, off until a test sets g_o2n_mh_on (1 the view, 2 the 60 frames, 4 the background found behind other draws: gpu_unseen's too). Off by default. An
       invalid line sets menu_hold_bad_line; the boot refuses. */
    uint32_t menu_hold, menu_hold_bad_line;
    /* rt_chain = off | loaded | on (P3R fork, sf331; o2n/rtchain.h): the render thread's work in front of a frame's first command list moved to where that thread waits anyway: materials whose
       parameters are through are evaluated at once, and the flush behind InitViews goes in front of the scene. loaded: hooks in place, switched off until poked. Off by default. */
    uint32_t rt_chain, rt_chain_bad_line;
    /* rhi_keep = off | loaded | on (P3R fork, sf335; o2n/bindfast.h state_keep): a target taken away and at once replaced, and a uniform buffer that is bound there already, are not recorded: a tenth of
       the records of a frame. Needs bind_fast. Off by default. An invalid line sets rhi_keep_bad_line; the boot refuses. */
    uint32_t rhi_keep, rhi_keep_bad_line;
    /* gpu_cut = off | early | any (P3R fork, sf331, sf436; o2n/bindfast.h): the frame's one long command buffer goes to the replay in pieces while the rest is still recorded. early: only
       what is drawn before the light (depth, shadow maps, G-buffer, motion); any: behind any draw. Off by default. An invalid line sets gpu_cut_bad_line; the boot refuses. */
    uint32_t gpu_cut, gpu_cut_bad_line;
    /* anim_fast = off | on | loaded (P3R fork, sf182; o2n/animfast.h): the game's hottest animation loops four bones at a time,
       with the same bits as a result. loaded: in place, switched off until poked (g_o2n_anim_on). Off by default. An invalid
       line sets anim_fast_bad_line; the boot refuses. */
    uint32_t anim_fast;
    uint32_t anim_fast_bad_line;
    /* bind_fast = off | on | loaded (P3R fork, sf184; o2n/bindfast.h): the resource tables and loose constants P3R uploads and
       binds before each draw are left out when the same bytes are bound already, and buffer addresses come from a flat table.
       loaded: in place, switched off until poked (g_o2n_bind_on). Off by default. An invalid line sets bind_fast_bad_line; the
       boot refuses. */
    uint32_t bind_fast;
    uint32_t bind_fast_bad_line;
    /* code_blocks = on | off (P3R fork, sf258): the game's modules lie so that the kernel can map them in blocks of 2 MiB (boot.c find_code). On by default;
       off, for tests: at any page, as before sf257, on purpose never where 64 KiB would fit. An invalid line sets code_blocks_bad_line; the boot refuses. */
    bool code_small;
    uint32_t code_blocks_bad_line;
    /* heap_blocks = off | <MiB that stay free, 32 to 1024> (P3R fork, sf258; o2n/gate.h g_o2n_heap_blocks). Off by default; an invalid line sets
       heap_blocks_bad_line; the boot refuses. */
    uint32_t heap_blocks;
    uint32_t heap_blocks_bad_line;
    /* hook_spare = <module>+0x<offset> 0x00000000 <words> (P3R fork, sf183; o2n/rewrite.h): that many words of the module's
       text, 8-byte aligned, which hold zeros and which nobody uses: hooks in places more than 128 MiB from the patch area jump
       through them (P3R's a57fix main: the rest of the page in front of the game's own text, main+0x47af50, 44 words; a hook
       takes 6). An invalid line sets hook_spare_bad_line; the boot refuses. */
    O2nPatch hook_spare_at;
    uint32_t hook_spare_words;
    uint32_t hook_spare_bad_line;
    /* gpu_velocity_bias = off | on | alternate [<constant> <slope>] (P3R fork, sf94; notes): UE draws
       the velocity buffer with the depth test "near or equal" against depth that other shaders wrote; the Switch 2's
       compiler gives both the same position bits, ours does not, so pixels pass or fail by chance: the hero's
       velocity has holes (stripes and checker patterns in the hair, the face, the clothes), and every temporal
       upscaler takes the camera's motion there instead of the body's. With it on, draws into the velocity target that
       test depth and write none get a depth bias towards the camera (reversed Z: positive; default 64 units of the
       depth's last place and half the slope), the game's own after them. alternate: every other frame pacing summary.
       Off by default. An invalid line sets velocity_bias_bad_line; the boot refuses. */
    uint32_t velocity_bias;
    float velocity_bias_by[2];
    uint32_t velocity_bias_bad_line;
    /* gpu_rawcap = <frames 2..32> [<out 0|1>] (P3R fork, sf84; notes; a MEASUREMENT for test runs):
       once the route pokes g_o2n_rawcap_go, the next <frames> runs of v3 each copy out a 384x216 window of what v3
       reads (the tone mapper's colour, depth, velocity, raw) and the View buffer, with out also v3's output over the
       matching window, into rawcap-<k>.bin in the log folder; the game runs at its own speed. 0 or no line: off. An
       invalid line sets rawcap_bad_line; the boot refuses. */
    uint32_t rawcap[2];
    uint32_t rawcap_bad_line;
    /* gpu_taau4 = off | on | v5 (P3R fork, sf87; the notes' learned upscaler, notes/upscaler/learned/
       BINDINGS.md; sf92: v5, BINDINGS5.md there, v5_pass1.dksh and v5_pass2.dksh alone, about 33 MiB):
       with gpu_taau3 on, FUpscalePS's draw goes through the learned passes instead of v3's: <game dir>/upscaler/
       v4_pass1.dksh, v4_pass2.dksh, v4_table.rgba8 and v4_table2.rg8 on the card (any network with that layout). Its
       targets take about 35 MiB at 1280x720 (v3 slim: 21). Missing or unsound files leave v3's passes. Off by default.
       An invalid line sets taau4_bad_line; the boot refuses. */
    uint32_t taau4;
    uint32_t taau4_bad_line;
    /* gpu_texinit_early = off | on | alternate (P3R fork): a texture init the game waits for is served ahead of the
       queued work when it only makes CPU state (no depth page kinds, no compression mapping, no levels left out, a
       pool with its whole block): nvn_dk.c tie_fits. The game threads otherwise wait for the whole queued replay
       (4.1 ms a frame at r62, exp187). alternate takes turns by frame pacing summary. Off by default. An invalid
       line sets texinit_early_bad_line; the boot refuses. */
    uint32_t texinit_early;
    uint32_t texinit_early_bad_line;
    /* gpu_rec_copy = off | on | alternate (P3R fork): the replay copies each piece of a command list into a cached
       buffer, 64 KiB at a time, and replays the records from there (nvn_dk.c replay_walk). P3R's command memory
       lies in pools with a GPU block, which the CPU does not cache, so every record read was a bus transaction.
       Same records, same order. alternate takes turns by frame pacing summary. Off by default. An invalid line
       sets rec_copy_bad_line; the boot refuses. */
    uint32_t rec_copy;
    uint32_t rec_copy_bad_line;
    /* gpu_rec_mirror = off | on | alternate (P3R fork, sf132, zero tax): the records of command memory go to a cached
       mirror of its pool in the runtime's GPU arena (nvn.c rec_mirror) instead of the game's memory, which the
       runtime maps uncached (gpu_cached_pools): the RHI thread writes and the replay reads cached memory, and the
       record copy (gpu_rec_copy) has nothing to do for them. The GPU never reads records. A pool over
       REC_MIRROR_POOL_MAX, or past REC_MIRROR_TOTAL_MAX in all, keeps its records in place. alternate takes turns by
       frame pacing summary for the command memory given from then on. Off by default. An invalid line sets
       rec_mirror_bad_line; the boot refuses. */
    uint32_t rec_mirror;
    uint32_t rec_mirror_bad_line;
    /* gpu_draw_stats = on | off (P3R fork, sf135, zero tax): the frame pacing's per-draw tallies (each draw's stage keys
       and its render-target set's shader and viewport counts, nvn_dk.c fp_draw), which only the report lines "GPU time
       by render-target set" read. Off leaves them out (~0.25 us a draw); the pass switches and their timestamps stay.
       draw_stats_off is 1 for off. An invalid line sets draw_stats_bad_line; the boot refuses. */
    uint32_t draw_stats_off;
    uint32_t draw_stats_bad_line;
    /* gpu_present_direct = off | on | alternate (P3R fork, sf141, zero tax): the frame's window texture is drawn into the
       swapchain image it will be presented in (its texture clears and render target binds go there, nvn_dk.c pd_*), so
       the present has no copy to make (0.43 ms of GPU a frame at 1280x720, exp278/279). Only for an RGBA8 window
       texture of the swapchain images' size with no crop; never while the port menu or a capture runs. A read of the
       window texture (a texture bind or a copy from it) or a copy into it turns it off for the boot. alternate takes
       turns by frame pacing summary. Off by default. An invalid line sets present_direct_bad_line; the boot refuses. */
    uint32_t present_direct;
    uint32_t present_direct_bad_line;
    /* gpu_texinit_post = off | on | alternate | loaded | check (P3R fork): a texel buffer the game makes in a pool that
       needs no state of the service thread is made on the game's own thread (slot, host record, image), with no call to
       wait for; the rest of its bookkeeping is queued in order (nvn_dk.c o2n_nvn_tex_post, NC_TEX_POSTED). P3R makes
       112-208 a frame at r62 (bone buffers). alternate takes turns by frame pacing summary; loaded is off until the live
       switch g_o2n_tpo_on turns it on; check makes them both ways and compares (sf184). Off by default. An invalid line
       sets texinit_post_bad_line; the boot refuses. */
    uint32_t texinit_post;
    uint32_t texinit_post_bad_line;
    /* gpu_kind_cache = on | off (P3R fork): a depth texture's pages get their page kind in the kind's depth mapping
       of the runtime's own (nvn_vpool.c) by an ioctl at every texture init; with on (the default) pages that already
       have it are left as they are (only that kind is ever given there and nothing gives it back), which saves the
       ioctl for the depth textures the game makes again every frame. kind_cache_off is 1 for off. An invalid line
       sets kind_cache_bad_line; the boot refuses. */
    uint32_t kind_cache_off;
    uint32_t kind_cache_bad_line;
    /* gpu_overlap_census = off | on (P3R fork): the diagnostic census of live textures' storage by GPU address that
       logs new textures whose storage overlaps a live one (nvn_dk.c ov_*). It moved half a sorted array of every
       live texture at each texture init and scanned it all at each finalize; now off unless asked. An invalid line
       sets overlap_census_bad_line; the boot refuses. */
    uint32_t overlap_census;
    uint32_t overlap_census_bad_line;
    /* gpu_vtg_test = <present a> <present b> (P3R fork, a MEASUREMENT; notes): deko3d sets the pixel
       stage's warp watermarks (method 0x514 = NVIDIA's SET_PS_WARP_WATERMARKS 0x1450: low 8, high = warps per SM)
       but never the vertex stages' (0x3e6 = SET_VTG_WARP_WATERMARKS 0x0f98), and writes 0 to 0xdd
       (SET_BALANCED_PRIMITIVE_WORKLOAD 0x0374). From present a on, every list of the game's queues starts with 0x3e6
       = the value deko3d gives 0x514; from present b on (0: never) also 0xdd = 0x11. The register's value before is
       unknown, so a run compares the windows before a with those after (one way, no going back). 0 0 (the default):
       off. An invalid line sets vtg_test_bad_line; the boot refuses. */
    uint32_t vtg_test[2];
    uint32_t vtg_test_bad_line;
    /* gpu_sync_cb_fence = on | off | alternate (P3R fork, nvn_dk.c o2n_nvn_serve_early): a sync wait waits for the
       queued work while a fence of its sync recorded in a command buffer has not been replayed (on, the default), or
       is answered at once from the sync's last fence that ran (off: Ounce2NX's early answer, which let P3R reuse a
       frame's resource IDs and memory before its draws ran). An invalid line sets sync_cb_fence_bad_line; the
       boot refuses. */
    uint32_t sync_cb_fence;
    uint32_t sync_cb_fence_bad_line;
    /* gpu_ubo_snap = off | check | fix | redirect (P3R fork, nvn.c put_buffer, nvn_dk.c OP_UBO_SNAP): uniform buffers
       of 6 KiB or less are copied at their bind (the shader resource view tables already are) and compared with
       their memory at the replay: check counts and logs the ones the game wrote over in between; fix also puts the
       copy back into the buffer in the command stream before the work that reads it; redirect binds the slot to
       the queue's own memory and puts the copy there instead, leaving the game's memory alone. Off by default. An
       invalid line sets ubo_snap_bad_line; the boot refuses. */
    uint32_t ubo_snap;
    uint32_t ubo_snap_bad_line;
    /* fps_adaptive_alt = on | off (P3R fork): fps_adaptive on in every second frame pacing summary only, for an
       A/B in one scene. An invalid line sets fps_adaptive_alt_bad_line; the boot refuses. */
    bool fps_adaptive_alt;
    uint32_t fps_adaptive_alt_bad_line;
    /* texture_size = full | 2048 | 1024 | 512: the Texture size setting's
       default for this game (0: full). An invalid line sets
       texture_size_bad_line; the boot refuses. */
    uint32_t texture_size;
    uint32_t texture_size_bad_line;
    /* render = <w>x<h> and dynamic_floor = <w>x<h>: the Render resolution
       and Lowest resolution settings' defaults for this game (0 without the
       line: the runtime's, 1280x720 and 640x360). An invalid line sets
       render_bad_line or floor_bad_line; the boot refuses. */
    uint16_t render_w, render_h;
    uint32_t render_bad_line;
    uint16_t floor_w, floor_h;
    uint32_t floor_bad_line;
    /* gpu_ordered_dither = keep | flat: whether ordered-dither tables in the
       shaders' own constants (o2n/dither.h) stay, or are flattened so that
       screen-door fades switch at half opacity (O2N_DITHER_*). An invalid
       line sets dither_bad_line; the boot refuses. */
    uint32_t dither;
    uint32_t dither_bad_line;
    /* gpu_timestamps = ns | raw: whether the timestamps in the game's GPU
       counter reports are given to it in nanoseconds (the default), or as
       the Switch 1 GPU writes them, 614.4 a microsecond (O2N_TS_*). An
       invalid line sets timestamps_bad_line; the boot refuses. */
    uint32_t timestamps;
    uint32_t timestamps_bad_line;
    /* gpu_bisect = <key> ... (lines add up, o2n/bisect.h) and gpu_bisect_ms =
       <phase length, 100-60000, default 2000>: a diagnostic that leaves out
       the listed shaders' draws in phases. A bad line sets bisect_bad_line;
       the boot refuses. */
    uint64_t bisect[256];
    uint32_t bisect_n;
    uint32_t bisect_ms;
    uint32_t bisect_bad_line;
    /* game_log = <module>+0x<offset> 0x<first word> [note]: the game's own
       debug print (o2n/gamelog.h). An invalid or excess line sets
       game_log_bad_line; the boot refuses. */
    O2nPatch game_log[O2N_GAME_LOG_MAX];
    uint32_t game_log_count;
    uint32_t game_log_bad_line;
    /* probe = <module>+0x<offset> 0x<word there> [note] and probe_if =
       <module>+0x<offset> <test>: probes and their tests (o2n/gamelog.h).
       An invalid or excess line sets probe_bad_line / probe_if_bad_line;
       the boot refuses. */
    O2nPatch probe[O2N_PROBE_SLOTS]; /* the boot appends the present gate */
    uint32_t probe_count;
    uint32_t probe_bad_line;
    /* present_gate = <module>+0x<offset> 0x<word there> w<n> [max<k>] [note]:
       the instruction that stores the game's decision whether this frame is
       shown, from register w<n>, w0..w15 (o2n/pgate.h). The runtime sets that
       register just before it runs. max<k>: the most frames a shown one may
       end (the game's skip mode), 1 to O2N_PGATE_KMAX; 0 when not given. An
       invalid or second line sets present_gate_bad_line; the boot refuses. */
    O2nPatch present_gate;
    uint8_t present_gate_reg, present_gate_kmax;
    bool has_present_gate;
    uint32_t present_gate_bad_line;
    /* present_gate_keep = <key> ... (lines add up, at most
       O2N_PGATE_KEEP_MAX keys, o2n/pgate.h): the shaders frames not shown
       run. With any, those frames run only the dispatches of these compute
       shaders, the draws whose vertex or fragment shader is one of them
       (without their passes' clears), copies, synchronisation and state. A
       bad line, or keys without a present_gate line, sets
       present_gate_keep_bad_line; the boot refuses. */
    uint64_t present_gate_keep[O2N_PGATE_KEEP_MAX];
    uint32_t present_gate_keep_n;
    uint32_t present_gate_keep_bad_line;
    /* frame_steps = <module>+0x<offset> 0x<word there> x<n> [max<k>] [note]:
       an instruction that runs once at the start of each frame in which the
       profile's code runs the game's step several times (o2n/pgate.h). Just
       before it runs, the runtime sets x<n> (x0..x15) to the steps of this
       frame, or to 0 for a frame the present gate began as not shown. With
       bits 32 and up of x<n> set, the profile's code asks something else
       there (O2N_STEPS_ASK_NOW, O2N_STEPS_ASK_ONE).
       max<k>: the most steps, 1 to O2N_PGATE_KMAX; 0 when not given. An
       invalid or second line sets frame_steps_bad_line; the boot refuses. */
    O2nPatch frame_steps;
    uint8_t frame_steps_reg, frame_steps_kmax;
    bool has_frame_steps;
    uint32_t frame_steps_bad_line;
    /* scene_gpu_time = <module>+0x<offset> 0x<word there> x<n>
       [over <p>/<n> under <p>/<n> hold <p>] [note]: an instruction of the
       game's dynamic-resolution controller that reads a frame's GPU time in
       nanoseconds from x<n> (x0..x15), for a budget of one 60 Hz refresh.
       With dynamic resolution the runtime puts there the GPU time of the
       last shown frame on that budget (scaled from the fps limit's), just
       before it runs (o2n/gfx.h o2n_nvn_scene_gpu_time). The hold describes
       the controller: it acts after <n> frames in a row over <p> percent of
       a refresh (one decimal), or <n> under <p>; hold <p> lies between, in
       its dead band. The three come together or not at all. An invalid or
       second line sets scene_gpu_time_bad_line; the boot refuses. */
    O2nPatch scene_gpu_time;
    uint8_t scene_gpu_time_reg;
    bool has_scene_gpu_time;
    uint32_t scene_gpu_time_bad_line;
    uint16_t scene_gpu_over, scene_gpu_under, scene_gpu_hold; /* per mille; 0: no hold */
    uint8_t scene_gpu_over_n, scene_gpu_under_n;
    O2nPeekCond probe_if[O2N_PROBE_MAX];
    uint32_t probe_if_count;
    uint32_t probe_if_bad_line;
    /* shader_swap = [@<option>] <key> <key> [note]: the game's shader with
       the first key is loaded as the pack's module with the second key
       (O2nShaderSwap). An invalid or excess line, or an option not declared
       above it, sets shader_swap_bad_line; the boot refuses. */
    O2nShaderSwap shader_swap[O2N_SHADER_SWAP_MAX];
    uint32_t shader_swap_count;
    uint32_t shader_swap_bad_line;
    /* shader_depth_off = [@<option>] <key> [note]: the pixel shader with
       that key is loaded without its depth output (O2nShaderDepthOff). An
       invalid or excess line, a key named twice, or an option not declared
       above it, sets shader_depth_off_bad_line; the boot refuses. */
    O2nShaderDepthOff shader_depth_off[O2N_SHADER_DEPTH_OFF_MAX];
    uint32_t shader_depth_off_count;
    uint32_t shader_depth_off_bad_line;
    /* upscale = <group> [<value>]: the option group of the game's
       upscalers. The player's upscaling setting picks a member; with none,
       the member "<group>:<value>" (upscale_plain, a simple stretch) is on,
       for the scene below the picture under dynamic resolution, or no
       member without a value. Empty without the line. A bad line sets
       option_bad_line. */
    char upscale_group[O2N_OPTION_NAME_MAX];
    char upscale_plain[O2N_OPTION_NAME_MAX];
    /* scene_upscale = on: the game stretches its scene to the picture in a
       pass of its own, and the members of the upscale group named after a
       runtime upscaler ("<group>:sharp", "<group>:fsr1", o2n/upscale.h)
       run that upscaler there instead (nvn_dk.c scene_stretch). A bad line
       sets option_bad_line. */
    bool scene_upscale;
    /* scene_fxaa = [@<option>] on: the runtime's FXAA runs on the scene
       before its upscale, in the DLSS stand-in (on the network's input
       before its copy or upscale, nvn_dk.c dlss_upscale) and in place of
       the game's stretch of a lowered scene (nvn_dk.c scene_stretch; the
       runtime's bilinear pass when no upscaler is chosen); always, or with
       an option only while it is on (scene_fxaa_opt, the option's index +
       1). Once; a bad line, or an option not declared above it, sets
       scene_fxaa_bad_line; the boot refuses. */
    bool scene_fxaa;
    uint32_t scene_fxaa_opt;
    uint32_t scene_fxaa_bad_line;
} O2nGameInfo;

/* False if the file is missing or has no valid title_id. */
bool o2n_game_info_load(O2nGameInfo *gi, const char *path);
/* Whether option k (0-based index into gi->option) is on: the player's
   choice in cfg if there is one (*chosen = true), else the default. For a
   member of a group, a choice for any member decides: the first member
   chosen on is on, the others are off. A member of the upscale group
   follows cfg's upscaling instead (o2n_upscaling_member; with none, the
   plain member), and *chosen says whether upscaling is set. */
bool o2n_option_on(const O2nGameInfo *gi, const O2nConfig *cfg, uint32_t k, bool *chosen);
/* The length of name's group ("res" in "res:720"), 0 if it has none. */
size_t o2n_option_group_len(const char *name);
/* True if a and b are members of the same group. */
bool o2n_option_same_group(const char *a, const char *b);
/* The render sizes gi offers, largest first, written to out (cap entries):
   1280x720 and the 16:9 sizes 1152x648, 1024x576, 960x540, 864x486,
   768x432, 704x396, 640x360, 576x324, 512x288, 448x252 and 416x234 that lie
   a whole number of size_step steps below 1280x720, the same number across and down. Only
   1280x720 without size_step. Returns the count. */
uint32_t o2n_render_sizes(const O2nGameInfo *gi, O2nSize *out, uint32_t cap);
/* The index in that list of the largest size not above w x h on either
   side, or the smallest size when all are above. */
uint32_t o2n_render_size_index(const O2nGameInfo *gi, uint32_t w, uint32_t h);
/* The option index of the upscale group member cfg's upscaling names, or
   -1 for none (no upscaling, an empty one, or a value gi does not declare
   in its upscale group). */
int o2n_upscaling_member(const O2nGameInfo *gi, const O2nConfig *cfg);
/* The runtime's present upscaler cfg's upscaling names (o2n/upscale.h
   O2N_UP_*) for a game without an upscale group of its own; O2N_UP_NONE
   for a game with one (it upscales itself) or no cfg. */
uint32_t o2n_present_upscale(const O2nGameInfo *gi, const O2nConfig *cfg);
/* The runtime upscaler (o2n/upscale.h O2N_UP_*) that replaces the game's
   own stretch of its scene: the upscale group member cfg's upscaling names,
   when its value names one and gi has scene_upscale; else O2N_UP_NONE. */
uint32_t o2n_scene_upscale(const O2nGameInfo *gi, const O2nConfig *cfg);
/* Whether the runtime's FXAA runs before the scene's upscale (scene_fxaa):
   its line without an option, or with its option on in cfg. */
bool o2n_scene_fxaa(const O2nGameInfo *gi, const O2nConfig *cfg);
/* Whether gi can change the scene size while the game runs: a dyn site
   (the game's own controller), a ranked size, a scene_gpu_time hook (the
   game's controller fed the GPU time) or a live site (the runtime's own
   controller). Without one, dynamic resolution has nothing to work with. */
bool o2n_scene_dynamic(const O2nGameInfo *gi);
/* Whether gi reads the live scene size (a live.lo or live.hi site). */
bool o2n_scene_live(const O2nGameInfo *gi);
/* The address live.lo and live.hi sites get (boot: the runtime's live
   scene size, o2n/gfx.h; 0 until set, as in the host tools). */
void o2n_scene_set_live_addr(uint64_t addr);
/* The sizes in effect (O2nSceneSite above) for cfg (NULL: the defaults):
   the render size (snapped to the list above), the picture, the cap, and
   with dynamic resolution (on, an fps limit, a floor below the render
   size, o2n_scene_dynamic) the floor and its steps. False (choice->on
   false) when gi has no scene_size sites. */
bool o2n_scene_choice(const O2nGameInfo *gi, const O2nConfig *cfg, O2nSceneChoice *choice);
/* The defaults a game's profile gives, for what cfg does not set: the
   upscaling is the upscale group's member that is on by default
   ("option = up:fsr1 on ..."), else none. Boot and the settings app call
   it after loading both files. */
void o2n_config_game_defaults(O2nConfig *cfg, const O2nGameInfo *gi);
/* Reset to defaults: deletes the settings file at path (a game without one
   starts with the defaults, as after a fresh install, and follows its
   profile's defaults when they change), then sets cfg to what loading would
   give now: the defaults, and gi's (NULL: none) on top. False, and cfg left
   as it was, when the file is there and cannot be deleted. */
bool o2n_config_reset(O2nConfig *cfg, const O2nGameInfo *gi, const char *path);

/* The name of the removed profile key gone_key (O2nGameInfo), and in *why
   what replaced it. */
const char *o2n_config_gone(uint32_t key, const char **why);
/* The choice above and the patches for the scene_size sites, written to out
   (cap entries). Returns the number of patches, or -1 with err set when a
   size does not fit its site (a float that one movz cannot load) or out is
   full. */
int o2n_scene_patches(const O2nGameInfo *gi, const O2nConfig *cfg, O2nSceneChoice *choice,
                      O2nPatch *out, uint32_t cap, char *err, size_t errsz);
/* The words boot checks and applies, written to out (cap entries, at least
   O2N_PATCH_USE_MAX): the profile's patches whose option is on (or that
   have none), then the scene size words (choice as above; their number in
   *scene_words). Returns the number of words, or -1 with err set when a
   scene word fails or one word is patched twice (both would pass the check
   of the old word, and the last would win). */
int o2n_patch_plan(const O2nGameInfo *gi, const O2nConfig *cfg, O2nSceneChoice *choice,
                   O2nPatch *out, uint32_t cap, uint32_t *scene_words, char *err, size_t errsz);

const char *o2n_trace_name(O2nTraceMode m);
const char *o2n_stop_name(O2nBootStop s);
const char *o2n_level_name(int level);
