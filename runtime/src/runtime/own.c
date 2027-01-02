/* P3R fork (7.32): what some mods' own programs do. See o2n/own.h. The game's threads: no libc, no file, no log. */
#include "o2n/own.h"

#include <stddef.h>
#include <switch.h>

#include "o2n/sounds.h"
#include "o2n/util.h"

#define AT(x) ((x) + 0x47B000u) /* the code of the program begins so far before what its listing counts from */
#define HZ 19200000ull

/* One of the party (cheats.c knows the same place). */
#define ONE_NO 0x04u /* 16 bits: 1 the party */
#define ONE_WHO 0x08u
#define ONE_HP 0x0Cu
#define ONE_SP 0x10u
#define ONE_LEVEL 0x1Cu /* the hero's */
#define ONE_THEIRS 0x50u /* everybody else's: their Persona's */
#define FIGHTER_ONE 0x328u

/* A battle's result: whose level has gone up, a bit each, and the levels. */
#define RESULT_INFO 0x270u
#define INFO_UP 0x48u
#define INFO_LEVELS 0x50u

/* The page with the three qualities, and the object that holds them. */
#define PAGE_STATE 0x38u /* above 9: it goes away */
#define PAGE_SHOWN 0x13A8u /* how far each of the three names has come, one behind the other */
#define SHOWN_SIZE 0xA0u
#define SHOWN_NOW 0x28u
#define HELD_POINTS 0x28u /* two numbers each; the second */
#define HELD_TABLE 0x30u
#define TABLE_RANKS 0x30u

typedef struct {
    const int32_t *need; /* so many points more for the next one */
    int32_t n, room;
} Rank;
typedef struct {
    const uint16_t *s;
    int32_t n, room;
} Text;

typedef void (*Guard)(uint8_t *fighter);
typedef void (*Level)(uint8_t *result, uint8_t *up, int32_t *level);
typedef void (*Menu)(uint8_t *title);
typedef void (*Page)(uint8_t *page, uint32_t layer, void *more);
typedef int32_t (*Most)(uint8_t *one);
typedef void (*Play)(int32_t cue, uint32_t how);
typedef uint8_t *(*Held)(void);
typedef void (*Size)(const Text *t, float *w, float *h, uint32_t font, void *style);
typedef void (*Draw)(uint32_t rgba, const Text *t, uint32_t layer, uint32_t font, void *style, float x, float y, float z, float scale, float angle, float mid_x, float mid_y);

static bool g_ask[O2N_OWN_N];
static int32_t g_n[O2N_OWN_N][4];
static uint64_t g_orig[O2N_OWN_N];
static Most g_hp, g_sp;
static Play g_play;
static Held g_held;
static Size g_size;
static Draw g_draw;
static uint8_t g_levels[16];
static uint64_t g_play_at; /* the level's music: a moment behind the picture, when the battle's own has been let go */

/* Without a mod that has brought it the music would stop, and nothing be heard. */
static void play(int32_t cue)
{
    if (o2n_sounds_brought("bgm", cue)) {
        g_play(cue, 0);
    }
}

static int32_t i32(const uint8_t *p)
{
    return (int32_t)o2n_rd32(p);
}

static void add(int32_t *v, int32_t level, int32_t part, int32_t cap, int32_t most)
{
    int32_t n = (level * part + 99) / 100;
    n = n > cap ? cap : n;
    if (*v < most) {
        *v = *v + n > most ? most : *v + n;
    }
}

static void guard(uint8_t *fighter)
{
    uint8_t *const one = *(uint8_t **)(void *)(fighter + FIGHTER_ONE);
    ((Guard)(uintptr_t)g_orig[O2N_OWN_GUARD])(fighter);
    if (one && *(const uint16_t *)(const void *)(one + ONE_NO) == 1u && i32(one + ONE_HP) > 0) {
        const int32_t *const n = g_n[O2N_OWN_GUARD];
        const int32_t level = i32(one + ONE_WHO) == 1 ? *(const int16_t *)(const void *)(one + ONE_LEVEL) : one[ONE_THEIRS];
        add((int32_t *)(void *)(one + ONE_HP), level, n[0], n[2], g_hp(one));
        add((int32_t *)(void *)(one + ONE_SP), level, n[1], n[3], g_sp(one));
    }
}

static void level(uint8_t *result, uint8_t *up, int32_t *now)
{
    ((Level)(uintptr_t)g_orig[O2N_OWN_LEVEL])(result, up, now);
    const uint8_t *const info = *(uint8_t **)(void *)(result + RESULT_INFO);
    const uint8_t *const levels = info ? *(uint8_t *const *)(const void *)(info + INFO_LEVELS) : NULL;
    const uint32_t who = info ? *(const uint16_t *)(const void *)(info + INFO_UP) : 0;
    for (uint32_t i = 1; levels && i <= 12u; i++) {
        if ((who >> i & 1u) && g_levels[i] != levels[i]) { /* (the page asks more than once) */
            g_levels[i] = levels[i];
            g_play_at = armGetSystemTick() + HZ / 5u;
        }
    }
}

static void menu(uint8_t *title)
{
    ((Menu)(uintptr_t)g_orig[O2N_OWN_MENU])(title);
    play(g_n[O2N_OWN_MENU][0]);
}

static uint32_t digits(uint16_t *to, int32_t v)
{
    uint16_t back[12];
    uint32_t n = 0, k = 0;
    do {
        back[n++] = (uint16_t)('0' + v % 10);
        v /= 10;
    } while (v);
    while (n) {
        to[k++] = back[--n];
    }
    return k;
}

static void points(uint8_t *page, uint32_t layer, void *more)
{
    static const float x[3] = {1800.0f, 1642.0f, 1068.0f}, y[3] = {808.0f, 429.0f, 844.0f};
    ((Page)(uintptr_t)g_orig[O2N_OWN_POINTS])(page, layer, more);
    const uint8_t *const held = g_held();
    const uint8_t *const have = held ? *(uint8_t *const *)(const void *)(held + HELD_POINTS) : NULL;
    const uint8_t *const table = held ? *(uint8_t *const *)(const void *)(held + HELD_TABLE) : NULL;
    const Rank *const ranks = table ? *(const Rank *const *)(const void *)(table + TABLE_RANKS) : NULL;
    for (uint32_t i = 0; have && ranks && i < 3u; i++) {
        const uint8_t *const shown = page + PAGE_SHOWN + i * SHOWN_SIZE;
        float bright = i32(shown) ? *(const float *)(const void *)(shown + SHOWN_NOW) : 0.0f;
        bright = i32(page + PAGE_STATE) > 9 ? 1.0f - bright : bright;
        const int32_t p = i32(have + 8u * i + 4u);
        int32_t from = 0, k = 0;
        while (k < ranks[i].n && p >= from + ranks[i].need[k]) {
            from += ranks[i].need[k++];
        }
        if (!(bright > 0.0f) || p < 0 || (k == ranks[i].n && p == from)) {
            continue;
        }
        uint16_t s[28];
        uint32_t n = 0;
        if (k == ranks[i].n) { /* the last one is reached */
            s[n++] = '+';
            n += digits(s + n, p - from);
        } else {
            n = digits(s, p - from);
            s[n++] = '/';
            n += digits(s + n, ranks[i].need[k]);
        }
        s[n++] = 0;
        const Text t = {s, (int32_t)n, 28};
        float w = 0.0f, h = 0.0f;
        g_size(&t, &w, &h, 1, NULL);
        g_draw(0xFFFFFF00u | (uint32_t)(255.0f * (bright < 1.0f ? bright : 1.0f)), &t, layer, 1, NULL, x[i] - w * 0.5f, y[i] - h * 0.5f, 0.0f, 1.0f, -9.0f, w * 0.5f, h * 0.5f);
    }
}

bool o2n_own_ask(const char *words)
{
    static const struct {
        const char *name;
        uint32_t n;
    } k[O2N_OWN_N] = {{"guard", 4}, {"level", 1}, {"menu", 1}, {"points", 0}};
    for (uint32_t i = 0; i < O2N_OWN_N; i++) {
        const char *s = words;
        const char *a = k[i].name;
        while (*a && *s == *a) {
            s++;
            a++;
        }
        if (*a) {
            continue;
        }
        int32_t v[4] = {0};
        for (uint32_t j = 0; j < k[i].n; j++) {
            if (*s++ != ' ' || *s < '0' || *s > '9') {
                return false;
            }
            while (*s >= '0' && *s <= '9' && v[j] < 100000) {
                v[j] = v[j] * 10 + (*s++ - '0');
            }
        }
        if (*s) {
            return false;
        }
        for (uint32_t j = 0; j < 4u && !g_ask[i]; j++) { /* of two mods the first */
            g_n[i][j] = v[j];
        }
        g_ask[i] = true;
        return true;
    }
    return false;
}

/* How each of the functions begins. */
enum { F_GUARD, F_LEVEL, F_MENU, F_PAGE, F_PLAY, F_HELD, F_SIZE, F_DRAW, F_HP, F_SP, F_N };
static const struct {
    uint32_t at, w[4];
    const char *what;
} k_f[F_N] = {
    [F_GUARD] = {AT(0x9EEA9Cu), {0xf9419400u, 0x141037acu, 0xf9419400u, 0x14103122u}, "who goes on guard"},
    [F_LEVEL] = {AT(0xA376A8u), {0xd503237fu, 0xa9bd7bfdu, 0xa90157f6u, 0xa9024ff4u}, "whose level has gone up"},
    [F_MENU] = {AT(0x12B4D88u), {0xd503237fu, 0xa9bd7bfdu, 0xa90157f6u, 0xa9024ff4u}, "the title's menu"},
    [F_PAGE] = {AT(0xFE3320u), {0xd503237fu, 0x6db63befu, 0x6d0133edu, 0x6d022bebu}, "the page of the qualities"},
    [F_PLAY] = {AT(0xEA9F5Cu), {0xd503237fu, 0xd100c3ffu, 0xa9027bfdu, 0x910083fdu}, "the music"},
    [F_HELD] = {AT(0xB96AD4u), {0xd503237fu, 0xa9bf7bfdu, 0x910003fdu, 0x940a194du}, "what holds the qualities"},
    [F_SIZE] = {AT(0xB29BD0u), {0xd503237fu, 0xd100c3ffu, 0xa9027bfdu, 0x910083fdu}, "the size of a text"},
    [F_DRAW] = {AT(0xB2BC80u), {0xd503237fu, 0xfc160feeu, 0x6d0133edu, 0x6d022bebu}, "what draws a text"},
    [F_HP] = {AT(0xDF9B10u), {0xd503237fu, 0xa9ba7bfdu, 0xa9016ffcu, 0xa90267fau}, "the health"},
    [F_SP] = {AT(0xDF9D00u), {0xd503237fu, 0xa9ba7bfdu, 0xa9016ffcu, 0xa90267fau}, "the spirit"},
};
/* What each of the four needs, the one it stands in first. */
static const uint8_t k_need[O2N_OWN_N][5] = {
    [O2N_OWN_GUARD] = {F_GUARD, F_HP, F_SP, F_N, F_N},
    [O2N_OWN_LEVEL] = {F_LEVEL, F_PLAY, F_N, F_N, F_N},
    [O2N_OWN_MENU] = {F_MENU, F_PLAY, F_N, F_N, F_N},
    [O2N_OWN_POINTS] = {F_PAGE, F_HELD, F_SIZE, F_DRAW, F_N},
};

uint32_t o2n_own_look(uint32_t k, const uint8_t *text, uint64_t size, const char **other)
{
    *other = NULL;
    if (k >= O2N_OWN_N || !g_ask[k]) {
        return 0;
    }
    for (uint32_t i = 0; i < 5u && k_need[k][i] != F_N; i++) {
        const uint32_t f = k_need[k][i];
        for (uint32_t w = 0; w < 4u; w++) {
            if ((uint64_t)k_f[f].at + 16u > size || o2n_rd32(text + k_f[f].at + 4u * w) != k_f[f].w[w]) {
                *other = k_f[f].what;
                return k_f[k_need[k][0]].at;
            }
        }
    }
    return k_f[k_need[k][0]].at;
}

uint64_t o2n_own_target(uint32_t k)
{
    return k == O2N_OWN_GUARD ? (uint64_t)(uintptr_t)guard : k == O2N_OWN_LEVEL ? (uint64_t)(uintptr_t)level : k == O2N_OWN_MENU ? (uint64_t)(uintptr_t)menu : (uint64_t)(uintptr_t)points;
}

void o2n_own_ready(uint32_t k, uint64_t orig, uint64_t code)
{
    g_hp = (Most)(uintptr_t)(code + k_f[F_HP].at);
    g_sp = (Most)(uintptr_t)(code + k_f[F_SP].at);
    g_play = (Play)(uintptr_t)(code + k_f[F_PLAY].at);
    g_held = (Held)(uintptr_t)(code + k_f[F_HELD].at);
    g_size = (Size)(uintptr_t)(code + k_f[F_SIZE].at);
    g_draw = (Draw)(uintptr_t)(code + k_f[F_DRAW].at);
    g_orig[k] = orig;
}

void o2n_own_tick(void)
{
    if (__builtin_expect(g_play_at != 0, 0) && armGetSystemTick() > g_play_at) {
        g_play_at = 0;
        play(g_n[O2N_OWN_LEVEL][0]);
    }
}
