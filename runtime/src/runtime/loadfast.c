/* P3R fork (sf540 to sf561), fast_loads. See o2n/loadfast.h. The game's thread, but for what is said: no libc, no file, no heap, no log, no thread storage. */

#include <switch.h>

#include "o2n/loadfast.h"
#include "o2n/romfs_io.h"
#include "o2n/util.h"

/* main.elf. As the game's script asks after a fade (0xb39330): the game's instance, its part that holds the fades, the player of fades (+0x60), its state (+0x30: 1 the screen is filled, 2 on its way). And
 * UFldManagerSubsystem::IsLoadingField (0xd3d058): two bits of its flags (+0x40) and a third. Only read: the game's own way to a part (0x3b55800) keeps an empty answer for good where the part is not there yet, and what stands
 * at 0x15c2294 makes the class anew (exp591). */
#define F_BOOST 0x1827424u  /* FPlatformMisc::SetCPUBoost */
#define F_WORK 0xE1D014u    /* the instance, NULL before there is one: called, as the game does all the time */
#define P_FADES 0x79C0B58u  /* the class of the part with the player of fades: its pointer, NULL before it is there */
#define P_FIELDS 0x79AB240u /* UFldManagerSubsystem's */
#define W_PARTS 0xF0u       /* the instance's parts, a TMap of 24 bytes an entry: class, part; +8 how many, +0x34 given back */
#define PARTS_MOST 1024u
static const struct {
    uint32_t off, word;
} k_is[] = {
    {0xE1D01Cu, 0xF9400100u},  {0xE1D034u, 0xF943C001u},  {0x178A2ECu, 0xF945AD00u}, {0x178A2F0u, 0xB4000040u}, {0x15C227Cu, 0xF9412100u}, {0x3B5580Cu, 0xB9401808u},
    {0x3B55810u, 0xB9404409u}, {0xB39398u, 0xF9403013u}, {0xB393ECu, 0xB9803268u},  {0xD3D058u, 0xB9404008u},  {0xD3D060u, 0x53124908u},
};

#define WINDOW 4800000ull   /* a quarter of a second, in ticks of 19.2 MHz: how much is read in it */
#define MUCH (512u << 10)   /* more than music and voices */
#define WAIT 38400000ull    /* nothing read for two seconds: the game waits for something else */
#define FILM 19200000ull    /* behind a film's last picture */
#define AFTER 3840000ull    /* 0.2 s behind a load: what the card took for a frame says nothing of the place yet */

volatile uint32_t g_o2n_lf_on = 27u;
volatile uint32_t g_o2n_lf_ms = 60u;
volatile uint32_t g_o2n_lf_much = 0u; /* (sf575) 1: much read behind a filled screen is a load as well, whatever the game says of its fields. A battle begins like that, its caption over it, and a talk in which a voice is read: it stood on 1 for a day, and there the pictures stumbled and captions and portraits winked (exp603) */
volatile uint32_t g_o2n_lf_hue; /* the fade's colour, as it lies there */
volatile uint32_t g_o2n_lf_draws = 14u; /* (sf577) no more draws than that on the screen: the fade and its sign are eleven; a talk on a black screen has forty and more, and must not stumble */
extern volatile uint32_t g_o2n_us_win; /* nvn_dk.c */
volatile uint32_t g_o2n_lf_steady = 3u; /* frames a level has to have been loading before the mode: behind the one between two of them the sky is caught anew for the light (six faces, 16 ms of the card, 95 in the mode) */
volatile uint32_t g_o2n_lf_n[O2N_LFN_N];
extern volatile uint32_t g_o2n_movie_pics; /* movie_h264.c: pictures given to the game */

static uint8_t *(*g_work)(void);
static void (*g_boost)(uint32_t on);
static uint64_t g_code; /* main.elf's 0 in the loaded main */
static volatile float *g_limit;
static volatile uint32_t g_hold, g_freed; /* read by other threads */
static volatile uint64_t g_until;

uint32_t o2n_lf_setup(uint64_t boost, uint64_t limits)
{
    if (o2n_rd32((const void *)(uintptr_t)boost) != 0xD503237Fu) { /* a function begins there */
        return 0;
    }
    volatile float *const l = (volatile float *)(uintptr_t)limits;
    for (uint32_t i = 0; i < O2N_LF_LIMITS; i++) {
        if (!(l[i] > 0.0f && l[i] <= 100.0f)) {
            return 0;
        }
    }
    const uint64_t code = boost - F_BOOST;
    for (uint32_t i = 0; i < sizeof(k_is) / sizeof(k_is[0]); i++) {
        if (o2n_rd32((const void *)(uintptr_t)(code + k_is[i].off)) != k_is[i].word) {
            return 2u;
        }
    }
    g_code = code;
    g_limit = l;
    g_boost = (void (*)(uint32_t))(uintptr_t)boost;
    __atomic_store_n(&g_work, (uint8_t *(*)(void))(uintptr_t)(code + F_WORK), __ATOMIC_RELEASE);
    return 1u;
}

/* A part of the instance by its class. */
static const uint8_t *part(const uint8_t *work, uint32_t cls_at)
{
    const uint64_t cls = *(const volatile uint64_t *)(uintptr_t)(g_code + cls_at);
    const uint8_t *const map = work + W_PARTS, *const e = *(const uint8_t *const volatile *)map;
    const uint32_t n = o2n_rd32(map + 8u);
    if (!cls || !e || n > PARTS_MOST || o2n_rd32(map + 0x34u)) {
        return NULL;
    }
    for (uint32_t i = 0; i < n; i++) {
        if (*(const uint64_t *)(e + 24u * i) == cls) {
            return *(const uint8_t *const *)(e + 24u * i + 8u);
        }
    }
    return NULL;
}

/* The engine's limits: objects, more of them while a level is urgent, levels in, the same, levels out. The first, the third and the fifth get ms (0: the game's own again). */
static void limits(uint32_t ms)
{
    static uint32_t now;
    static float own[O2N_LF_LIMITS], put[O2N_LF_LIMITS];
    if (ms == now) {
        return;
    }
    for (uint32_t i = 0; i < O2N_LF_LIMITS; i++) {
        if (!now || g_limit[i] != put[i]) { /* what the settings files made of it, or what the game has set meanwhile */
            own[i] = g_limit[i];
        }
        put[i] = ms && !(i & 1u) && (float)ms > own[i] ? (float)ms : own[i];
        g_limit[i] = put[i];
    }
    now = ms;
}

bool o2n_lf_frame(void)
{
    static const uint8_t *whose, *fades, *fields; /* found once: they live as long as the instance */
    static uint64_t since, had, busy, seen, began; /* the window's start, the bytes read until then; when much was read last, or the load began; a film's last picture; the load's start */
    static uint32_t under, gap, pics, steady, held;
    static bool much, waits, mode;
    if (!__atomic_load_n(&g_work, __ATOMIC_ACQUIRE)) {
        return false;
    }
    const uint64_t now = armGetSystemTick();
    const uint8_t *const work = g_work();
    uint32_t fade = 0, flags = 0;
    if (work != whose) {
        whose = work;
        fades = fields = NULL;
    }
    if (work) {
        fades = fades ? fades : part(work, P_FADES);
        fields = fields ? fields : part(work, P_FIELDS);
        const uint8_t *const p = fades ? *(const uint8_t *const volatile *)(fades + 0x60u) : NULL;
        fade = p ? o2n_rd32(p + 0x30u) : 0u;
        g_o2n_lf_hue = p ? o2n_rd32(p + 0x5cu) : 0u;
        flags = fields ? o2n_rd32(fields + 0x40u) : 0u;
    }
    uint64_t reads, bytes;
    o2n_romfs_io_stats(&reads, &bytes);
    if (now - since >= WINDOW) {
        much = bytes - had >= MUCH;
        busy = much ? now : busy;
        since = now;
        had = bytes;
    }
    const uint32_t shown = g_o2n_movie_pics;
    seen = shown != pics ? now : seen;
    pics = shown;
    /* A load: the screen is filled, and a place is on its way or much is read. Between two levels the game says for a frame that nothing loads. Where nothing has come for two seconds it waits for something else: a button. */
    const uint32_t before = under;
    gap = ((flags & 3u) && (flags >> 18 & 1u)) || (much && g_o2n_lf_much) ? 0u : gap + 1u;
    const bool is = fade == 1u && __atomic_load_n(&g_o2n_us_win, __ATOMIC_RELAXED) <= g_o2n_lf_draws && (!gap || (under && gap < 2u)) && (!seen || now - seen >= FILM);
    if (is && !under && !waits) {
        busy = began = now;
        held = g_o2n_lf_n[O2N_LFN_HELD];
        g_o2n_lf_n[O2N_LFN_LOADS]++;
    }
    const bool idle = is && now - busy >= WAIT;
    g_o2n_lf_n[O2N_LFN_WAITED] += idle && !waits;
    waits = idle;
    under = is && !idle ? under + 1u : 0u;
    steady = under && !gap ? steady + 1u : 0u;
    if (under) {
        __atomic_store_n(&g_until, now + AFTER, __ATOMIC_RELEASE);
    }
    if (before && !under) {
        const uint32_t ms = (uint32_t)(armTicksToNs(now - began) / 1000000u);
        g_o2n_lf_n[O2N_LFN_LAST] = ms;
        g_o2n_lf_n[O2N_LFN_MS] += ms;
    }
    g_o2n_lf_n[O2N_LFN_FADE] = fade;
    g_o2n_lf_n[O2N_LFN_FIELDS] = flags;
    g_o2n_lf_n[O2N_LFN_UNDER] = under;
    const uint32_t on = under ? g_o2n_lf_on : 0u;
    limits(on & 2u ? g_o2n_lf_ms : 0u);
    /* Only where the main view is not rendered: with it, and the card at a sixth of its speed, a load takes longer than it ever did (exp597: 106 ms a frame). Given back in the first frame in which nothing loads: the card is
       itself again for the first one that is seen. */
    if (((on & 1u) && steady >= g_o2n_lf_steady && g_o2n_lf_n[O2N_LFN_HELD] != held) != mode) {
        mode = !mode;
        g_boost(mode);
    }
    __atomic_store_n(&g_hold, under >= 2u && (on & 8u), __ATOMIC_RELEASE); /* and so was the frame before: the render thread may be at that one still */
    __atomic_store_n(&g_freed, (on & 16u) != 0, __ATOMIC_RELEASE);
    return (on & 16u) != 0;
}

bool o2n_lf_freed(void)
{
    return __atomic_load_n(&g_freed, __ATOMIC_ACQUIRE) != 0;
}

bool o2n_lf_lately(void)
{
    return armGetSystemTick() < __atomic_load_n(&g_until, __ATOMIC_ACQUIRE);
}

bool o2n_lf_held(void)
{
    const bool held = __atomic_load_n(&g_hold, __ATOMIC_ACQUIRE) != 0;
    g_o2n_lf_n[O2N_LFN_HELD] += held;
    return held;
}
