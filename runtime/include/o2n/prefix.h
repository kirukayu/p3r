#pragma once

/*
 * Modules rewritten offline by a57fix (projects/p3r/re/a57fix).
 *
 * a57fix writes `<module>.a57fix.ini` next to each module it rewrote:
 *
 *   module = sdk             the file name in exefs
 *   nso_name = nnSdk         the name inside the NSO
 *   build_id = <32 hex digits: the rewritten module's ID>
 *   original_build_id = <the Switch 2 module's ID>
 *   delta = 0x...            how far the old image moved (stubs in front)
 *   ticks = scaled | kept
 *   svc = gate | keep
 *   gate_slot = 0x...        module offset of the 8-byte gate address (svc = gate)
 *
 * Such a module is not rewritten at boot: the runtime only checks that no
 * word of it still needs rewriting, and stores the SVC trampoline's address
 * in its gate slot. Its SVC stubs call o2n_svc_trampoline with the register
 * contract of rewrite.c's (w16 = number, x17 = trampoline, x30 into the stub,
 * the game's x29/x30 pushed just above the gate frame, and the stub's `ldp`
 * followed by `b site+4`), so gate.c's site_of() and caller_of() hold. While
 * the slot is zero a stub issues its SVC directly.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    bool present;
    bool svc_gate;
    bool ticks_scaled;
    uint64_t delta;
    uint64_t gate_slot; /* module offset; valid when svc_gate */
    char build_id[33];
    char original_build_id[33];
} O2nPrefix;

/* Reads `<exefs>/<module>.a57fix.ini`. Returns 0 with out->present false
 * when there is no manifest, 0 with present true when it parsed, and -1 with
 * a reason when it exists but is malformed. Launcher thread only (newlib). */
int o2n_prefix_read(const char *exefs, const char *module, O2nPrefix *out, char *err,
                    size_t errsz);
