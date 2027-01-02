/* P3R fork (7.32): the page Cheats of the port's menu. See o2n/cheats.h. The game's thread: no libc, no file, no log. */
#include "o2n/cheats.h"

#include <stddef.h>

#include "o2n/util.h"

/* The object with everything a save holds: the party, one after the other by their numbers (0: nobody), and the money. */
#define PARTY 0x1B0u
#define ONE 0x2B4u
#define ONE_NO 0x04u /* 16 bits: 1 the party, 2 others */
#define ONE_HP 0x0Cu
#define ONE_SP 0x10u
#define ONE_THEURGY 0x14u
#define THEURGY_MOST 1000
#define PARTY_MOST 12u
#define MONEY 0x4260u
#define MONEY_MOST 9999999

typedef uint8_t *(*Work)(void);
typedef uint32_t (*There)(uint32_t no);
typedef int32_t (*Most)(uint8_t *one);
typedef void (*Money)(int32_t yen);
typedef float (*Rate)(void *self);
typedef uint32_t (*Percent)(void *self);
/* What an attack or a spell does to somebody: less than nothing is harm, more is healing. */
typedef int32_t (*Harm)(uint32_t what, const uint8_t *who, const uint8_t *whom, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e);
static Work g_work;
static There g_there;
static Most g_hp, g_sp;
static Money g_money;
static There g_theurgy; /* (asked without a number) */
static Rate g_rate;
static Harm g_harm;
static Percent g_shuffle;
volatile uint32_t g_o2n_cheat_exp = 1, g_o2n_cheat_dealt = 1, g_o2n_cheat_taken = 100, g_o2n_cheat_shuffle, g_o2n_cheat_full, g_o2n_cheat_money;

static float rate(void *self)
{
    return g_rate(self) * (float)g_o2n_cheat_exp;
}

#define HARM_MOST 9999
static bool enemy(const uint8_t *one)
{
    return one && *(const uint16_t *)(const void *)(one + ONE_NO) == 2u;
}

/* Told by who is hit: a spell that is thrown back at the party is harm taken, whoever spoke it. */
static int32_t harm(uint32_t what, const uint8_t *who, const uint8_t *whom, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e)
{
    const int32_t v = g_harm(what, who, whom, a, b, c, d, e);
    const uint32_t times = g_o2n_cheat_dealt, share = g_o2n_cheat_taken;
    if (v >= 0 || !whom) {
        return v;
    }
    if (enemy(whom)) {
        if (times <= 1u || enemy(who) || v <= -HARM_MOST) {
            return v;
        }
        const int64_t m = (int64_t)v * times;
        return m < -HARM_MOST ? -HARM_MOST : (int32_t)m;
    }
    if (share == 100u) {
        return v;
    }
    const int32_t m = (int32_t)((int64_t)v * share / 100);
    return !m && share ? -1 : m;
}

/* Of a hundred; the game throws 0 to 99 and holds it against this. */
static uint32_t shuffle(void *self)
{
    const uint32_t v = g_shuffle(self);
    return g_o2n_cheat_shuffle ? 100u : v;
}

bool o2n_cheats_also(uint32_t k, int64_t *from, uint64_t *to)
{
    static const int32_t at[O2N_CH_ALSO] = {0xDB0B90 - 0x13D0A50, 0x13D0E00 - 0x13D0A50};
    if (k >= O2N_CH_ALSO) {
        return false;
    }
    *from = at[k];
    *to = k == O2N_CH_HARM ? (uint64_t)(uintptr_t)harm : (uint64_t)(uintptr_t)shuffle;
    return true;
}

void o2n_cheats_also_ready(uint32_t k, uint64_t orig)
{
    if (k == O2N_CH_HARM) {
        __atomic_store_n(&g_harm, (Harm)(uintptr_t)orig, __ATOMIC_RELEASE);
    } else {
        __atomic_store_n(&g_shuffle, (Percent)(uintptr_t)orig, __ATOMIC_RELEASE);
    }
}

bool o2n_cheats_has(uint32_t k)
{
    return k == O2N_CH_HARM ? __atomic_load_n(&g_harm, __ATOMIC_ACQUIRE) != NULL : __atomic_load_n(&g_shuffle, __ATOMIC_ACQUIRE) != NULL;
}

uint64_t o2n_cheats_target(void)
{
    return (uint64_t)(uintptr_t)rate;
}

const char *o2n_cheats_look(const uint8_t *text, uint64_t size, uint32_t at)
{
    /* how each of them begins: pacibsp and the three words behind it; the first has the address of the engine's world before it */
    static const struct {
        int32_t from;
        uint32_t w[4];
        const char *what;
    } k[] = {{0, {0xd503237fu, 0xa9be7bfdu, 0xf9000bf3u, 0x910003fdu}, "the experience"},
             {O2N_CH_WORK, {0xd003bec8u, 0x913da108u, 0xf9400100u, 0xb40002a0u}, "what a save holds"},
             {O2N_CH_THERE, {0xd503237fu, 0xa9be7bfdu, 0xf9000bf3u, 0x910003fdu}, "who is with the party"},
             {O2N_CH_HP, {0xd503237fu, 0xa9ba7bfdu, 0xa9016ffcu, 0xa90267fau}, "the health"},
             {O2N_CH_SP, {0xd503237fu, 0xa9ba7bfdu, 0xa9016ffcu, 0xa90267fau}, "the spirit"},
             {O2N_CH_MONEY, {0xd503237fu, 0xa9be7bfdu, 0xa9014ff4u, 0x910003fdu}, "the money"},
             {O2N_CH_THEURGY, {0xd503237fu, 0xa9bf7bfdu, 0x910003fdu, 0x94008dfau}, "the Theurgy gauge"},
             {0xDB0B90 - 0x13D0A50, {0xd503237fu, 0xd10283ffu, 0x6d022bebu, 0x6d0323e9u}, "the damage"},
             {0x13D0E00 - 0x13D0A50, {0xd503237fu, 0xa9be7bfdu, 0xf9000bf3u, 0x910003fdu}, "Shuffle Time"}};
    for (uint32_t i = 0; i < sizeof(k) / sizeof(k[0]); i++) {
        const int64_t p = (int64_t)at + k[i].from;
        if (p < 0 || (uint64_t)p + sizeof(k[i].w) > size) {
            return k[i].what;
        }
        for (uint32_t w = 0; w < 4u; w++) {
            if (o2n_rd32(text + p + 4u * w) != k[i].w[w]) {
                return k[i].what;
            }
        }
    }
    return NULL;
}

void o2n_cheats_ready(uint64_t orig, uint64_t at)
{
    g_rate = (Rate)(uintptr_t)orig;
    g_there = (There)(uintptr_t)(at + (int64_t)O2N_CH_THERE);
    g_hp = (Most)(uintptr_t)(at + (int64_t)O2N_CH_HP);
    g_sp = (Most)(uintptr_t)(at + (int64_t)O2N_CH_SP);
    g_money = (Money)(uintptr_t)(at + (int64_t)O2N_CH_MONEY);
    g_theurgy = (There)(uintptr_t)(at + (int64_t)O2N_CH_THEURGY);
    __atomic_store_n(&g_work, (Work)(uintptr_t)(at + (int64_t)O2N_CH_WORK), __ATOMIC_RELEASE);
}

bool o2n_cheats_there(void)
{
    return __atomic_load_n(&g_work, __ATOMIC_ACQUIRE) != NULL;
}

/* The game's own healing has it so: three figures for the party, whatever has been put on. */
static int32_t most(int32_t v, const uint8_t *one)
{
    return v > 999 && *(const uint16_t *)(const void *)(one + ONE_NO) != 2u ? 999 : v;
}

void o2n_cheats_tick(void)
{
    const uint32_t full = g_o2n_cheat_full, money = g_o2n_cheat_money;
    if (__builtin_expect(!(full | money), 1) || !o2n_cheats_there()) {
        return;
    }
    uint8_t *const w = g_work();
    if (!w) {
        return;
    }
    if (money && *(const int32_t *)(const void *)(w + MONEY) != MONEY_MOST) {
        g_money(MONEY_MOST);
    }
    const bool theurgy = (full & 4u) && (g_theurgy(0) & 1u);
    for (uint32_t i = 1; full && i <= PARTY_MOST; i++) {
        uint8_t *const one = w + PARTY + i * ONE;
        int32_t *const hp = (int32_t *)(void *)(one + ONE_HP), *const sp = (int32_t *)(void *)(one + ONE_SP);
        if (*hp <= 0 || !(g_there(i) & 1u)) { /* whoever is down stays down: the battle has it so already */
            continue;
        }
        const int32_t a = most(g_hp(one), one), b = most(g_sp(one), one);
        if ((full & 1u) && *hp < a) {
            *hp = a;
        }
        if ((full & 2u) && *sp < b) {
            *sp = b;
        }
        int32_t *const th = (int32_t *)(void *)(one + ONE_THEURGY);
        if (theurgy && *th < THEURGY_MOST) {
            *th = THEURGY_MOST;
        }
    }
}
