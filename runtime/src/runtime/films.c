/* P3R fork (7.32): the colours of films that mods bring. See o2n/films.h. The game's threads come through here: no libc, no heap, no thread storage. */
#include "o2n/films.h"

#include <arm_neon.h>
#include <switch.h>

#include "o2n/arena.h"
#include "o2n/log.h"
#include "o2n/spin.h"
#include "o2n/util.h"

/* A picture as the library describes it (criManaPlayer_ReferFrame's second argument): its number, how many planes, and each: where, its bytes, how many of them in a row, from row to row, and rows. */
#define FI_NO 0x00u
#define FI_PLANES 0x44u
#define FI_PLANE 0x48u
#define PL_SIZE 0x18u
#define PL_AT 0x00u
#define PL_BYTES 0x08u
#define PL_LINE 0x0Cu
#define PL_STEP 0x10u
#define PL_LINES 0x14u

/* The game goes on with some pictures before the card has the first of them. */
enum { ROOMS = 6 };
typedef struct {
    uint8_t *at;
    uint32_t cap, no;
    const void *player;
    const uint8_t *from;
} Room;

#define REST_NS 10000000000ull

static int32_t (*g_refer)(void *player, uint8_t *fi);
static Room g_room[ROOMS];
static uint32_t g_turn;
static uint64_t g_last; /* when one was last handed on, in ticks; 0: there is no room */
static O2nSpin g_lk = O2N_SPIN_INIT;
volatile uint32_t g_o2n_films_n[2]; /* pictures made over, and those there was no room for */

void o2n_films_mix(const uint8_t *u, uint32_t us, const uint8_t *v, uint32_t vs, uint8_t *to, uint32_t line, uint32_t lines)
{
    for (uint32_t y = 0; y < lines; y++, u += us, v += vs, to += 2u * line) {
        uint32_t x = 0;
        for (; x + 16u <= line; x += 16u) {
            const uint8x16x2_t two = {{vld1q_u8(u + x), vld1q_u8(v + x)}};
            vst2q_u8(to + 2u * x, two);
        }
        for (; x < line; x++) {
            to[2u * x] = u[x];
            to[2u * x + 1u] = v[x];
        }
    }
}

/* The colours of this picture in one plane; NULL when there is no room for them. The library is asked for the same picture several times until its time has come: it is made over once. */
static uint8_t *made(const void *player, uint32_t no, const uint8_t *u, uint32_t us, const uint8_t *v, uint32_t vs, uint32_t line, uint32_t lines)
{
    const uint32_t need = 2u * line * lines;
    for (uint32_t i = 0; i < ROOMS; i++) {
        const Room *const m = &g_room[i];
        if (m->at && m->player == player && m->no == no && m->from == u && m->cap >= need) {
            return m->at;
        }
    }
    Room *const m = &g_room[g_turn++ % ROOMS];
    if (m->cap < need) {
        if (m->at) {
            o2n_gpu_arena_free(m->at);
        }
        m->at = o2n_gpu_arena_alloc(0x1000u, need);
        m->cap = m->at ? need : 0u;
    }
    m->player = NULL;
    if (!m->at) {
        g_o2n_films_n[1]++;
        return NULL;
    }
    o2n_films_mix(u, us, v, vs, m->at, line, lines);
    m->player = player;
    m->no = no;
    m->from = u;
    g_o2n_films_n[0]++;
    return m->at;
}

static int32_t refer(void *player, uint8_t *fi)
{
    const int32_t r = g_refer(player, fi);
    const uint32_t planes = r == 1 && fi ? o2n_rd32(fi + FI_PLANES) : 0u;
    if (planes < 3u) {
        return r;
    }
    uint8_t *const one = fi + FI_PLANE + PL_SIZE, *const two = one + PL_SIZE;
    const uint8_t *const u = (const uint8_t *)(uintptr_t)o2n_rd64(one + PL_AT), *const v = (const uint8_t *)(uintptr_t)o2n_rd64(two + PL_AT);
    const uint32_t line = o2n_rd32(one + PL_LINE), lines = o2n_rd32(one + PL_LINES), us = o2n_rd32(one + PL_STEP), vs = o2n_rd32(two + PL_STEP);
    if (!u || !v || !line || line > 4096u || !lines || lines > 4096u || us < line || vs < line || o2n_rd32(two + PL_LINE) != line || o2n_rd32(two + PL_LINES) != lines) {
        return r;
    }
    o2n_spin_lock(&g_lk);
    const bool first = !g_last;
    g_last = armGetSystemTick();
    uint8_t *const at = made(player, o2n_rd32(fi + FI_NO), u, us, v, vs, line, lines);
    o2n_spin_unlock(&g_lk);
    if (first) {
        O2N_INFO("films: one of the library's own kind: its colours, two planes of %u x %u, are handed on as one (%s)", line, lines, at ? "ok" : "NO ROOM");
    }
    if (at) {
        o2n_wr64(one + PL_AT, (uint64_t)(uintptr_t)at);
        o2n_wr32(one + PL_BYTES, 2u * line * lines);
        o2n_wr32(one + PL_LINE, 2u * line);
        o2n_wr32(one + PL_STEP, 2u * line);
        if (planes == 3u) {
            o2n_wr32(fi + FI_PLANES, 2u);
        }
    }
    return r;
}

uint64_t o2n_films_target(void)
{
    return (uint64_t)(uintptr_t)refer;
}

void o2n_films_ready(uint64_t own)
{
    g_refer = (int32_t(*)(void *, uint8_t *))(uintptr_t)own;
}

void o2n_films_rest(void)
{
    if (!__atomic_load_n(&g_last, __ATOMIC_RELAXED) || armTicksToNs(armGetSystemTick() - __atomic_load_n(&g_last, __ATOMIC_RELAXED)) < REST_NS) {
        return;
    }
    uint8_t *gone[ROOMS];
    o2n_spin_lock(&g_lk);
    for (uint32_t i = 0; i < ROOMS; i++) {
        gone[i] = g_room[i].at;
        g_room[i] = (Room){0};
    }
    g_last = 0;
    o2n_spin_unlock(&g_lk);
    for (uint32_t i = 0; i < ROOMS; i++) {
        if (gone[i]) {
            o2n_gpu_arena_free(gone[i]);
        }
    }
}
