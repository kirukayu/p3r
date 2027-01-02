/* P3R fork (sf261): the camera answers the stick at once. See o2n/camstep.h. No file, no log, no thread storage here: the game's thread. */

#include <switch.h>

#include <string.h>

#include "o2n/camstep.h"
#include "o2n/gfx.h"

/* UFldCameraBehaviorFree (main.elf 0xc23240 reads them): the camera, the state, and for both axes: full speed, the time to it, the time from it, the wait before,
   the wait after, the speed now. */
#define B_CAMERA 0xC8u
#define B_YAW 0xE8u
#define B_PITCH 0x104u
#define B_STATE 0x220u
#define C_STICK 0x25Cu /* the camera's: the stick, three floats */
enum { P_FULL, P_UP, P_DOWN, P_WAIT, P_AFTER, P_NOW };
#define AT_ONCE 0.001f /* s: the code divides by the times */

volatile uint32_t g_o2n_cam_direct;
volatile uint32_t g_o2n_cam_log[O2N_CAM_RING][8], g_o2n_cam_log_n;

typedef void (*Step)(uint8_t *behaviour, float dt);
static Step g_step, g_hero;

volatile uint32_t g_o2n_cam_late = 1u, g_o2n_cam_late_n[2];
volatile float g_o2n_cam_late_at[6];
static float g_dead;        /* the game's dead zone for the sticks, the hero's (0.2), seen as the hero walks */
static float g_sign[2];     /* the player's settings: which way round each axis goes; 0 until seen */

static float size(float v)
{
    return v < 0.0f ? -v : v;
}

/* What the game makes of a stick (main.elf 0xd88dc4, 0xd88760). The left one first: from 0.95 on it is all the way, below that its way over 0.95, up to a fifth more
   towards the diagonals. Both: an axis under 0.06 does not count, the way of the rest with the whole stick's length, 1 at the most; under 0.1016 and under the dead
   zone it is nothing. */
static void stick_of(uint32_t which, const int32_t raw[2], float out[2])
{
    float x = (float)raw[0] / 32767.0f, y = (float)raw[1] / 32767.0f, len = __builtin_sqrtf(x * x + y * y);
    if (which == 0u && len > 1e-4f) {
        const float dx = x / len, dy = y / len, a = size(0.70710683f * (dy - dx)), b = size(0.70710683f * (dy + dx));
        const float k = ((a > b ? a : b) - 0.70710683f) / 0.29289f, far_ = k < 0.0f ? 0.0f : k > 1.0f ? 1.0f : k;
        const float to = len > 0.95f ? 1.0f : len / 0.95f * (1.0f + 0.2f * far_);
        len = to < 1.0f ? to : 1.0f;
        x = dx * len;
        y = dy * len;
    }
    const float a = size(x) < 0.06f ? 0.0f : x, b = size(y) < 0.06f ? 0.0f : y, way = __builtin_sqrtf(a * a + b * b), l = len < 1.0f ? len : 1.0f;
    const bool none = way < 1e-4f || l < 0.1015625f || l < g_dead;
    out[0] = none ? 0.0f : a / way * l;
    out[1] = none ? 0.0f : b / way * l;
}

/* (sf271) What the game makes of the right stick on Tartarus' floors, read off what the camera had there (exp411: 0.9156 gave 0.8749, 0.4883 gave 0.2419, 0.2747 nothing):
   each axis for itself, nothing under 0.325 and the rest of the way from there to 1. That is the Pro Controller's: a tenth in the game's pad layer (ProControllerDeadZone), then a quarter of the rest in the engine. (sf289) For
   Joy-Cons and the console in the hand the first is a fifth (JoyConDeadZone; main.elf 0x99dae0): nothing under 0.4. */
static const float k_dead[2] = {0.325f, 0.4f};
static float axis_of(int32_t raw, float dead)
{
    const float v = (float)raw / 32767.0f, m = size(v) < 1.0f ? size(v) : 1.0f, w = m < dead ? 0.0f : (m - dead) / (1.0f - dead);
    return v < 0.0f ? -w : w;
}
static void stick_on_floors(const int32_t raw[2], float dead, float out[2])
{
    for (uint32_t i = 0; i < 2u; i++) {
        out[i] = axis_of(raw[i], dead);
    }
}

/* (sf273) The whole way of the sticks. Three dead zones lie on top of each other in the game: a tenth of the way in its pad layer, a quarter of each axis in the engine's settings (DefaultInput.ini,
   Gamepad_LeftX and the others), a fifth of the rest in its own code (the hero's +0xe0). The first 46 % of a stick's way did nothing at all, then the camera jumped to 25 degrees a second (exp415: 0.43
   nothing, 0.55 41 degrees a second), and because the quarter is taken off each axis alone, all within 19 degrees of straight on was straight on. Direct reads the sticks itself: round, from 8 % of the
   way on (the console takes its own middle off before that: a stick at rest is 0), and from the middle of the way as fast as the game has it (way^1.5: 48, 69 and 97 degrees a second for 0.55, 0.67 and 0.82; the game 42, 64 and 92). */
#define OWN_DEAD 0.08f
#define OWN_FULL 0.95f
#define OP_BLOCKED 0x598u /* the input component: over 0 while it answers nothing */
#define OP_AXES 0xE24u    /* its four axes as the engine hands them on: left x, y, right x, y */
#define H_LITTLE 0.001f   /* the hero's dead zone while the port has its own */
volatile uint32_t g_o2n_stick_n[4], g_o2n_stick_own = 1u;
volatile uint64_t g_o2n_walk_tick;
typedef void (*Read)(void *op, uint8_t *input, float *left, float *right);
static Read g_read;
static float g_out[2][2];
static bool g_given[2]; /* the game was given our reading of that stick in this frame; the step that uses it takes it back */

static void own_way(const int32_t raw[2], float out[2])
{
    const float x = (float)raw[0] / 32767.0f, y = (float)raw[1] / 32767.0f, len = __builtin_sqrtf(x * x + y * y), w = (len - OWN_DEAD) / (OWN_FULL - OWN_DEAD), v = w < 0.0f ? 0.0f : w > 1.0f ? 1.0f : w;
    const float k = v > 0.0f ? v * __builtin_sqrtf(v) / len : 0.0f;
    out[0] = x * k;
    out[1] = y * k;
}

/* (sf587) The camera's: whoever turns it to the side with a thumb that is not quite level does not mean up or down. The game cuts 32 to 40 per cent off each axis alone; here the lesser way gives up so
   much of the greater one (some 10 degrees round straight on are straight on), and what is left begins at nothing. */
#define OWN_LEVEL 0.18f
static void cam_way(const int32_t raw[2], float out[2])
{
    float v[2];
    own_way(raw, v);
    for (uint32_t i = 0; i < 2u; i++) {
        const float m = size(v[i]), less = (m - OWN_LEVEL * size(v[1u - i])) / (1.0f - OWN_LEVEL), w = size(v[1u - i]) > m ? (less > 0.0f ? less : 0.0f) : m;
        out[i] = v[i] < 0.0f ? -w : w;
    }
}

/* (sf289) The hero walks at his whole walking speed from the least push on, so a stick that does not come back quite to its middle would keep him walking: he starts at a fifth of the way and stops under 15 %. The camera is slow there
   (3 degrees a second at 15 %) and starts at 8 %. The state is decided once a frame, in stick_read. */
#define WALK_FROM 0.2f
#define WALK_UNTIL 0.15f
static bool g_walks;
static bool walks(const int32_t raw[2])
{
    const float x = (float)raw[0] / 32767.0f, y = (float)raw[1] / 32767.0f, way = g_walks ? WALK_UNTIL : WALK_FROM;
    return x * x + y * y > way * way;
}

/* Whether the game's two axes are what it makes of this pad's stick, with either dead zone. (sf587) The engine has the right stick's up and down the other way round, and the game turns them back when it
   has read them: until sf586 a small tilt went out as it was and came back upside down, and one past the game's dead zone was taken for another pad's (GitHub, issue 7). Seen as the stick is pushed. */
static float g_round[2] = {1.0f, -1.0f}; /* the left one, the right one */
static bool goes_by(uint32_t which, const volatile float *had, const int32_t was[2])
{
    for (uint32_t k = 0; k < 4u; k++) {
        const float way = k & 1u ? -g_round[which] : g_round[which], x = axis_of(was[0], k_dead[k >> 1]), y = axis_of(was[1], k_dead[k >> 1]);
        if (size(had[0] - x) <= 0.02f && size(had[1] - way * y) <= 0.02f) {
            if (size(y) > 0.05f) {
                g_round[which] = way;
            }
            return true;
        }
    }
    return false;
}

/* The game asks for both sticks, once a frame, while the player may walk (main.elf 0xd88dc4). */
static void stick_read(void *op, uint8_t *input, float *left, float *right)
{
    float *const to[2] = {left, right};
    g_read(op, input, left, right);
    g_o2n_stick_n[0]++;
    if (!(*(const volatile float *)(input + OP_BLOCKED) > 0.0f)) {
        g_o2n_walk_tick = armGetSystemTick();
    }
    for (uint32_t i = 0; i < 2u; i++) {
        const volatile float *const had = (const volatile float *)(input + OP_AXES) + 2u * i;
        int32_t was[2], now[2];
        g_given[i] = false;
        if (g_o2n_cam_direct != 1u || !g_o2n_stick_own || *(const volatile float *)(input + OP_BLOCKED) > 0.0f || !o2n_pm_stick(i, was, now)) {
            continue;
        }
        if (!goes_by(i, had, was)) { /* it does not go by this pad, or holds it back */
            g_o2n_stick_n[3]++;
            continue;
        }
        (i ? cam_way : own_way)(now, g_out[i]);
        if (i == 0u && !(g_walks = walks(now))) {
            g_out[0][0] = g_out[0][1] = 0.0f;
        }
        to[i][0] = g_out[i][0];
        to[i][1] = g_round[i] * g_out[i][1];
        g_given[i] = true;
        g_o2n_stick_n[1u + i]++;
    }
}

/* Right before the camera moves: the stick as it is now, by the rule the game went by. */
static void newest(uint8_t *cam)
{
    int32_t was[2], now[2];
    if (g_given[1]) {
        volatile float *const at = (volatile float *)(cam + C_STICK);
        float v[2];
        g_given[1] = false;
        if (!g_o2n_cam_late || !o2n_pm_stick(1u, was, now)) {
            return;
        }
        cam_way(now, v);
        for (uint32_t i = 0; i < 2u; i++) {
            if (size(size(at[i]) - size(g_out[1][i])) > 0.001f) { /* somebody else moves the camera */
                g_o2n_cam_late_n[1]++;
                return;
            }
            if (size(at[i]) > 0.002f) { /* the player's settings: which way round */
                g_sign[i] = (at[i] < 0.0f) == (g_out[1][i] < 0.0f) ? 1.0f : -1.0f;
            }
        }
        for (uint32_t i = 0; i < 2u; i++) {
            at[i] = g_sign[i] != 0.0f ? g_sign[i] * v[i] : at[i];
        }
        g_o2n_cam_late_n[0]++;
        return;
    }
    if (!g_o2n_cam_late || !o2n_pm_stick(1u, was, now)) {
        return;
    }
    volatile float *const in = (volatile float *)(cam + C_STICK);
    float a[2], b[2], to[2];
    bool heard = false;
    for (uint32_t rule = g_dead > 0.0f ? 0u : 1u; rule < 3u && !heard; rule++) {
        if (rule == 0u) {
            stick_of(1u, was, a);
            stick_of(1u, now, b);
        } else {
            stick_on_floors(was, k_dead[rule - 1u], a);
            stick_on_floors(now, k_dead[rule - 1u], b);
        }
        heard = a[0] != 0.0f || a[1] != 0.0f; /* the middle: see above */
        for (uint32_t i = 0; i < 2u && heard; i++) {
            const float had = in[i];
            if (size(a[i]) > 0.1f && size(size(had) - size(a[i])) < 0.02f) {
                g_sign[i] = (had < 0.0f) == (a[i] < 0.0f) ? 1.0f : -1.0f;
            }
            heard = size(had - g_sign[i] * a[i]) < 0.02f;
            to[i] = g_sign[i] * b[i];
        }
    }
    for (uint32_t i = 0; i < 2u; i++) {
        g_o2n_cam_late_at[i] = a[i];
        g_o2n_cam_late_at[2u + i] = in[i];
        g_o2n_cam_late_at[4u + i] = b[i];
    }
    if (heard) {
        in[0] = to[0];
        in[1] = to[1];
        g_o2n_cam_late_n[0]++;
    } else if (a[0] != 0.0f || a[1] != 0.0f) {
        g_o2n_cam_late_n[1]++;
    }
}

static uint32_t bits(float f)
{
    uint32_t w;
    memcpy(&w, &f, sizeof(w));
    return w;
}

static void cam_step(uint8_t *b, float dt)
{
    volatile float *const axis[2] = {(volatile float *)(b + B_YAW), (volatile float *)(b + B_PITCH)};
    const uint32_t mode = g_o2n_cam_direct;
    float own[2][P_NOW];
    for (uint32_t a = 0; a < 2u && mode; a++) {
        for (uint32_t i = P_UP; i < P_NOW; i++) {
            own[a][i] = axis[a][i];
        }
        axis[a][P_WAIT] = axis[a][P_AFTER] = 0.0f;
        if (mode == 1u) {
            axis[a][P_UP] = axis[a][P_DOWN] = AT_ONCE;
        }
    }
    uint8_t *const cam = *(uint8_t *const *)(b + B_CAMERA);
    const uint64_t pad = g_o2n_pad_tick, now = armGetSystemTick();
    if (mode && cam) {
        newest(cam);
    }
    g_step(b, dt);
    for (uint32_t a = 0; a < 2u && mode; a++) {
        for (uint32_t i = P_UP; i < P_NOW; i++) {
            axis[a][i] = own[a][i];
        }
    }
    volatile uint32_t *const l = g_o2n_cam_log[g_o2n_cam_log_n % O2N_CAM_RING];
    l[0] = (uint32_t)__atomic_load_n(&g_o2n_gfx.frames, __ATOMIC_RELAXED);
    l[1] = pad && now > pad ? (uint32_t)((now - pad) * 10u / 192u) : 0u;
    l[2] = *(const volatile uint32_t *)(b + B_STATE);
    l[3] = bits(dt);
    l[4] = cam ? *(const volatile uint32_t *)(cam + C_STICK) : 0u;
    l[5] = cam ? *(const volatile uint32_t *)(cam + C_STICK + 4u) : 0u;
    l[6] = bits(axis[0][P_NOW]);
    l[7] = bits(axis[1][P_NOW]);
    __atomic_store_n(&g_o2n_cam_log_n, g_o2n_cam_log_n + 1u, __ATOMIC_RELEASE);
}

/* The hero's component (UFldPlayerDailyComp and its kin): the frames a turn of the stick goes through in, a small one and a large one. */
#define H_DEAD 0xE0u  /* the sticks' dead zone */
#define H_SMALL 0xECu
#define H_LARGE 0xF4u

#define H_STICK 0x350u /* the left stick, three floats */
volatile uint32_t g_o2n_hero_n[3];

static void hero_step(uint8_t *h, float dt)
{
    volatile int32_t *const small = (volatile int32_t *)(h + H_SMALL), *const large = (volatile int32_t *)(h + H_LARGE);
    const int32_t a = *small, b = *large;
    const float dead = *(const volatile float *)(h + H_DEAD);
    const bool own = g_read && g_o2n_cam_direct == 1u && g_o2n_stick_own;
    g_dead = dead > H_LITTLE && dead < 0.9f ? dead : dead == H_LITTLE ? g_dead : 0.0f;
    if (own ? dead > H_LITTLE && dead < 0.9f : dead == H_LITTLE && g_dead > 0.0f) { /* (sf273) the game's own again when the port does not read the sticks */
        *(volatile float *)(h + H_DEAD) = own ? H_LITTLE : g_dead;
    }
    int32_t was[2], now[2];
    if (own && g_given[0]) {
        volatile float *const in = (volatile float *)(h + H_STICK);
        g_given[0] = false;
        if (g_o2n_cam_late && o2n_pm_stick(0u, was, now) && size(in[0] - g_out[0][0]) < 0.001f && size(in[1] - g_out[0][1]) < 0.001f) {
            float v[2] = {0.0f, 0.0f};
            if (g_walks) {
                own_way(now, v);
            }
            in[0] = v[0];
            in[1] = v[1];
            g_o2n_hero_n[0]++;
        } else {
            g_o2n_hero_n[1]++;
        }
        g_o2n_hero_n[2] = (uint32_t)((armGetSystemTick() - g_o2n_pad_tick) * 10u / 192u);
    } else if (!own && g_o2n_cam_direct == 1u && g_o2n_cam_late && g_dead > 0.0f && o2n_pm_stick(0u, was, now)) {
        volatile float *const in = (volatile float *)(h + H_STICK);
        float then_[2], new_[2];
        stick_of(0u, was, then_);
        stick_of(0u, now, new_);
        const bool heard = (then_[0] != 0.0f || then_[1] != 0.0f) && size(in[0] - then_[0]) < 0.02f && size(in[1] - then_[1]) < 0.02f;
        if (heard) {
            in[0] = new_[0];
            in[1] = new_[1];
        }
        g_o2n_hero_n[heard ? 0 : 1]++;
        g_o2n_hero_n[2] = (uint32_t)((armGetSystemTick() - g_o2n_pad_tick) * 10u / 192u);
    }
    const bool once = g_o2n_cam_direct == 1u && a > 0 && a <= 60 && b > 0 && b <= 60;
    if (once) {
        *small = *large = 1;
    }
    g_hero(h, dt);
    if (once) {
        *small = a;
        *large = b;
    }
}

uint64_t o2n_cam_target(uint32_t which)
{
    return which == 2u ? (uint64_t)(uintptr_t)stick_read : (uint64_t)(uintptr_t)(which ? hero_step : cam_step);
}

void o2n_cam_ready(uint32_t which, uint64_t game_fn)
{
    if (which == 2u) {
        g_read = (Read)(uintptr_t)game_fn;
        return;
    }
    *(which ? &g_hero : &g_step) = (Step)(uintptr_t)game_fn;
}

bool o2n_cam_there(void)
{
    return g_step != NULL;
}
