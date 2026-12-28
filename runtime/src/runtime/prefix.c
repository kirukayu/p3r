#include "o2n/prefix.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "o2n/config.h"

static char *trim(char *s)
{
    while (*s && isspace((unsigned char)*s)) {
        s++;
    }
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) {
        *--e = 0;
    }
    return s;
}

static bool hex_id(const char *v, char out[33])
{
    if (strlen(v) != 32) {
        return false;
    }
    for (int k = 0; k < 32; k++) {
        if (!isxdigit((unsigned char)v[k])) {
            return false;
        }
        out[k] = (char)tolower((unsigned char)v[k]);
    }
    out[32] = 0;
    return true;
}

static bool number(const char *v, uint64_t *out)
{
    char *end = NULL;
    unsigned long long n = strtoull(v, &end, 0);
    if (end == v || *end) {
        return false;
    }
    *out = n;
    return true;
}

int o2n_prefix_read(const char *exefs, const char *module, O2nPrefix *out, char *err,
                    size_t errsz)
{
    memset(out, 0, sizeof(*out));
    char path[O2N_PATH_MAX];
    snprintf(path, sizeof(path), "%s/%s.a57fix.ini", exefs, module);
    FILE *f = fopen(path, "r");
    if (!f) {
        return 0;
    }
    bool have_id = false, have_svc = false, have_ticks = false, have_slot = false;
    bool have_module = false;
    char line[256];
    int n = 0;
    int rc = 0;
    while (fgets(line, sizeof(line), f)) {
        n++;
        char *s = trim(line);
        if (!*s || *s == '#') {
            continue;
        }
        char *eq = strchr(s, '=');
        if (!eq) {
            snprintf(err, errsz, "%s.a57fix.ini line %d: no '='", module, n);
            rc = -1;
            break;
        }
        *eq = 0;
        char *k = trim(s), *v = trim(eq + 1);
        bool ok = true;
        if (!strcmp(k, "module")) {
            ok = !strcmp(v, module);
            have_module = true;
        } else if (!strcmp(k, "nso_name")) {
            ok = *v != 0;
        } else if (!strcmp(k, "build_id")) {
            ok = hex_id(v, out->build_id);
            have_id = ok;
        } else if (!strcmp(k, "original_build_id")) {
            ok = hex_id(v, out->original_build_id);
        } else if (!strcmp(k, "delta")) {
            ok = number(v, &out->delta);
        } else if (!strcmp(k, "ticks")) {
            ok = !strcmp(v, "scaled") || !strcmp(v, "kept");
            out->ticks_scaled = !strcmp(v, "scaled");
            have_ticks = ok;
        } else if (!strcmp(k, "svc")) {
            ok = !strcmp(v, "gate") || !strcmp(v, "keep");
            out->svc_gate = !strcmp(v, "gate");
            have_svc = ok;
        } else if (!strcmp(k, "gate_slot")) {
            ok = number(v, &out->gate_slot) && out->gate_slot % 8 == 0;
            have_slot = ok;
        } else {
            ok = false;
        }
        if (!ok) {
            snprintf(err, errsz, "%s.a57fix.ini line %d: bad '%s'", module, n, k);
            rc = -1;
            break;
        }
    }
    fclose(f);
    if (rc != 0) {
        return rc;
    }
    if (!have_module || !have_id || !have_svc || !have_ticks || (out->svc_gate && !have_slot)) {
        snprintf(err, errsz, "%s.a57fix.ini: missing keys", module);
        return -1;
    }
    out->present = true;
    return 0;
}
