/* P3R fork (sf77): the handheld panel's refresh rate through SaltyNX's sysmodule. See o2n/refresh.h. */

#include <switch.h>

#include "o2n/ipc.h"
#include "o2n/log.h"
#include "o2n/refresh.h"

/* SaltyNX's commands (saltysd_proc/source/service.c at its 2.1.4 tag: the handleService enum). The request's raw
   data {u64 'SFCI', u64 command, u64 argument} is what libnx's CMIF header {u32 magic, u32 version 0, u32 command,
   u32 token 0} followed by a u64 puts on the wire; the reply {u64 'SFCO', u64 result, u64 rate} reads the same way. */
#define SALTY_GET_RATE 10u
#define SALTY_SET_RATE 11u

static uint32_t g_rr_hz, g_rr_start_s, g_rr_len_s;
static uint64_t g_rr_boot;           /* ticks at setup */
static int g_rr_phase;               /* 0 waiting, 1 the test rate is set, 2 done */
static uint32_t g_rr_set;            /* the rate the runtime set and has not put back (0: none) */
/* P3R fork (sf122): display_rate_test = live. The PC writes a rate here through sys-botbase while the game runs (a
   watched test driven step by step: 55, 60, 52, 60, 50 as somebody answers); the supervisor's tick asks SaltyNX for each
   change, in handheld mode only. 60 puts the panel back; every way back to 60 above still holds. 0: nothing asked. */
volatile uint32_t g_o2n_refresh_live;
static bool g_rr_live_on;
static uint32_t g_rr_live_seen;

static Result salty_call(uint32_t cmd, uint64_t arg, uint64_t *out)
{
    Handle h = INVALID_HANDLE;
    Result rc = svcConnectToNamedPort(&h, "SaltySD");
    if (R_FAILED(rc)) {
        return rc;
    }
    Service s;
    serviceCreate(&s, h);
    if (out) {
        uint64_t rate = 0;
        rc = serviceDispatchOut(&s, cmd, rate);
        if (R_SUCCEEDED(rc)) {
            *out = rate;
        }
    } else {
        rc = serviceDispatchIn(&s, cmd, arg);
    }
    serviceClose(&s); /* the port has one session: never kept */
    return rc;
}

static void log_rate(const char *when)
{
    uint64_t hz = 0;
    Result rc = salty_call(SALTY_GET_RATE, 0, &hz);
    if (R_SUCCEEDED(rc)) {
        O2N_INFO("refresh: %s: the panel runs at %lu Hz (SaltyNX command 10)", when, (unsigned long)hz);
    } else {
        O2N_INFO("refresh: %s: SaltyNX's rate could not be read (0x%x)", when, rc);
    }
}

void o2n_refresh_setup(uint32_t hz, uint32_t start_s, uint32_t len_s)
{
    g_rr_hz = hz;
    g_rr_start_s = start_s;
    g_rr_len_s = len_s;
    g_rr_boot = armGetSystemTick();
    if (hz == 1u) { /* (sf122) display_rate_test = live: no timed test, the PC sets each rate */
        g_rr_live_on = true;
        g_rr_phase = 2;
        O2N_INFO("refresh: display_rate_test = live: the panel's rate comes from the PC (g_o2n_refresh_live), handheld "
                 "only; 60 Hz back on focus loss and when the game stops");
        return;
    }
    g_rr_phase = hz ? 0 : 2;
    if (hz) {
        O2N_INFO("refresh: display_rate_test: %u Hz from %u s after boot for %u s, handheld only; 60 Hz back at "
                 "the test's end, on focus loss and when the game stops",
                 hz, start_s, len_s);
    }
}

void o2n_refresh_restore(const char *why)
{
    const uint32_t was = __atomic_exchange_n(&g_rr_set, 0u, __ATOMIC_ACQ_REL);
    if (!was) {
        return;
    }
    Result rc = salty_call(SALTY_SET_RATE, 60, NULL);
    O2N_INFO("refresh: back to 60 Hz from %u (%s) -> 0x%x", was, why, rc);
    if (R_FAILED(rc)) {
        /* Once more: the port may have been busy with FPSLocker for a moment. */
        svcSleepThread(50000000ULL);
        rc = salty_call(SALTY_SET_RATE, 60, NULL);
        O2N_INFO("refresh: back to 60 Hz, second try -> 0x%x", rc);
    }
}

void o2n_refresh_tick(void)
{
    if (g_rr_live_on) { /* (sf122) display_rate_test = live */
        const uint32_t live = __atomic_load_n(&g_o2n_refresh_live, __ATOMIC_RELAXED);
        if (live != g_rr_live_seen) {
            g_rr_live_seen = live;
            if (live < 40u || live > 60u) {
                O2N_INFO("refresh: live: %u Hz is outside 40-60; left out", live);
            } else if (o2n_ipc_operation_mode() != 0) {
                O2N_INFO("refresh: live: %u Hz left out: the console is not in handheld mode (mode %d)", live,
                         o2n_ipc_operation_mode());
            } else if (live == 60u) {
                o2n_refresh_restore("live: 60 asked");
                log_rate("live");
            } else {
                Result rc = salty_call(SALTY_SET_RATE, live, NULL);
                O2N_INFO("refresh: live: %u Hz asked -> 0x%x", live, rc);
                if (R_SUCCEEDED(rc)) {
                    __atomic_store_n(&g_rr_set, live, __ATOMIC_RELEASE);
                }
                log_rate("live");
            }
        }
    }
    if (g_rr_phase >= 2) {
        return;
    }
    const uint64_t s = armTicksToNs(armGetSystemTick() - g_rr_boot) / 1000000000ull;
    if (g_rr_phase == 0 && s >= g_rr_start_s) {
        if (o2n_ipc_operation_mode() != 0) {
            O2N_INFO("refresh: display_rate_test left out: the console is not in handheld mode (mode %d)",
                     o2n_ipc_operation_mode());
            g_rr_phase = 2;
            return;
        }
        log_rate("before the test");
        Result rc = salty_call(SALTY_SET_RATE, g_rr_hz, NULL);
        O2N_INFO("refresh: display_rate_test: %u Hz asked -> 0x%x", g_rr_hz, rc);
        if (R_SUCCEEDED(rc)) {
            __atomic_store_n(&g_rr_set, g_rr_hz, __ATOMIC_RELEASE);
            log_rate("the test rate");
            g_rr_phase = 1;
        } else {
            g_rr_phase = 2;
        }
        return;
    }
    if (g_rr_phase == 1 && s >= (uint64_t)g_rr_start_s + g_rr_len_s) {
        o2n_refresh_restore("the test's end");
        log_rate("after the test");
        g_rr_phase = 2;
    }
}
