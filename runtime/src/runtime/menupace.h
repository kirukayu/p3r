#pragma once

/*
 * P3R fork, menu_hold bit 2: when the pause menu runs at a refresh a frame. No state but O2nMp, no calls: the host's tests run the same code.
 *
 * An even 30 is better than an uneven 45, so 60 has to earn its place. It is tried when what a frame needs at 30 (the longest of the GPU's work, the game's thread and the slowest thread, as pacing.c keeps
 * them) has been under MP_ENTER for MP_CALM frames. It ends at once when the menu closes; when frames come late (each one counts MP_MISS, a point is forgotten every MP_FORGET frames, MP_MOST end it: one long
 * frame at a page's turn does not); when the need stays over MP_LEAVE for MP_CALM frames. After an end for its own sake it rests, at 30, for MP_REST refreshes, twice as long each time, and half as long
 * again after MP_SOUND good frames.
 */

#include <stdbool.h>
#include <stdint.h>

#define MP_ENTER 15800u /* us, of 16667 */
#define MP_LEAVE 16900u
#define MP_CALM 10u
#define MP_MISS 4u
#define MP_FORGET 15u
#define MP_MOST 23u /* (sf528) was 11: three late pictures close together threw a menu back to 30 for seconds. One a second goes on for good, two end it after six seconds, four after two */
#define MP_REST 120u /* refreshes: 2 s; was 4 */
#define MP_REST_MOST 3840u
#define MP_SOUND 600u

enum { MP_STAY, MP_IN, MP_OUT_MENU, MP_OUT_MISS, MP_OUT_NEED };

typedef struct {
    bool on;
    uint32_t calm, over, score, tick, rest, next, good, held, more;
} O2nMp;

/* A frame begins. want: the menu is open and covers the world; returns what changed. */
static inline uint32_t mp_step(O2nMp *m, bool want, bool sound, uint32_t need, uint32_t held, uint32_t more)
{
    const bool late = held != m->held || more != m->more;
    m->held = held;
    m->more = more;
    m->next = m->next ? m->next : MP_REST;
    const uint32_t went = m->on ? 1u : 2u;
    m->rest = m->rest > went ? m->rest - went : 0u;
    if (!want || !sound) {
        const bool was = m->on;
        m->on = false;
        m->calm = m->over = m->score = m->good = 0;
        return was ? MP_OUT_MENU : MP_STAY;
    }
    if (!m->on) {
        m->calm = need && need <= MP_ENTER && !late ? m->calm + 1u : 0u;
        if (m->calm < MP_CALM || m->rest) {
            return MP_STAY;
        }
        m->on = true;
        m->over = m->score = m->tick = m->good = 0;
        return MP_IN;
    }
    m->score += late ? MP_MISS : 0u;
    if (++m->tick >= MP_FORGET) {
        m->tick = 0;
        m->score -= m->score ? 1u : 0u;
    }
    m->over = need > MP_LEAVE ? m->over + 1u : 0u;
    if (m->score < MP_MOST && m->over < MP_CALM) {
        if (++m->good >= MP_SOUND) {
            m->good = 0;
            m->next = m->next > MP_REST ? m->next / 2u : MP_REST;
        }
        return MP_STAY;
    }
    const uint32_t why = m->score >= MP_MOST ? MP_OUT_MISS : MP_OUT_NEED;
    m->on = false;
    m->calm = 0;
    m->rest = m->next;
    m->next = m->next * 2u < MP_REST_MOST ? m->next * 2u : MP_REST_MOST;
    return why;
}
