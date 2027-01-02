/* P3R fork (7.32): the game's sounds, packed anew by the builder. See o2n/soundpack.h; the work itself is hcz.c, which the builder has as well. */

#include <switch.h>

#include "o2n/hcz.h"
#include "o2n/log.h"
#include "o2n/soundpack.h"

#define ROOMS 4u                  /* calls at once: the engine has four threads that unpack for its files */
#define ROOM_BYTES (8u << 10)     /* what one needs (hcz_room) */

volatile uint32_t g_o2n_sp_n[O2N_SPN_N];

static uint8_t g_room[ROOMS][ROOM_BYTES] __attribute__((aligned(64)));
static uint32_t g_taken; /* a bit a room */
static bool g_on;

static inline void add(uint32_t k, uint32_t n)
{
    __atomic_add_fetch(&g_o2n_sp_n[k], n, __ATOMIC_RELAXED);
}

bool o2n_soundpack_start(void)
{
    g_on = hcz_room() <= ROOM_BYTES && hcz_ready();
    if (!g_on) {
        O2N_ERR("sounds: the table of the packed ones is not as it should be");
    }
    return g_on;
}

bool o2n_soundpack_give(void *out, uint32_t out_bytes, const uint8_t *in, uint32_t in_bytes)
{
    const uint64_t t0 = armGetSystemTick();
    uint32_t i = ROOMS;
    for (bool waited = false; g_on && i == ROOMS;) {
        uint32_t t = __atomic_load_n(&g_taken, __ATOMIC_RELAXED);
        for (i = 0; i < ROOMS && (t >> i & 1u); i++) {
        }
        if (i < ROOMS && !__atomic_compare_exchange_n(&g_taken, &t, t | 1u << i, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
            i = ROOMS; /* another thread was quicker */
        } else if (i == ROOMS) {
            add(O2N_SPN_WAITS, !waited);
            waited = true;
            svcSleepThread(500000);
        }
    }
    bool ok = false;
    if (i < ROOMS) {
        ok = hcz_unpack((HczRoom *)(void *)g_room[i], out, out_bytes, in, in_bytes);
        __atomic_and_fetch(&g_taken, ~(1u << i), __ATOMIC_RELEASE);
    }
    add(O2N_SPN_PIECES, 1u);
    add(O2N_SPN_KIB, out_bytes >> 10);
    add(O2N_SPN_US, (uint32_t)(armTicksToNs(armGetSystemTick() - t0) / 1000u));
    if (!ok) {
        add(O2N_SPN_BAD, 1u);
        static uint32_t said;
        if (__atomic_fetch_add(&said, 1u, __ATOMIC_RELAXED) < 4u) {
            O2N_ERR("sounds: a piece of %u bytes out of %u cannot be unpacked", out_bytes, in_bytes);
        }
    }
    return ok;
}
