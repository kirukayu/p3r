/* P3R fork (7.32): the colours of a mod for the interface. See o2n/tint.h. */
#include "o2n/tint.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "o2n/config.h"
#include "o2n/log.h"
#include "o2n/mods.h"
#include "o2n/util.h"

#include "tint_vsh_dksh.h"

#define WORDS (2u * O2N_TINT_PLACES + 4u)
#define THERE 0x01000000u
#define IN_MENU 0x01000000u /* with the mod's: only while the pause menu is open */

static uint32_t g_t[WORDS]; /* the game's colour | THERE, the mod's; behind them the rule */
static uint32_t g_n;
uint32_t g_o2n_tints;

static uint32_t place(uint32_t key)
{
    return key * 0x9E3779B1u >> 24;
}

static bool hex6(const char *s, uint32_t *v)
{
    *v = 0;
    for (uint32_t i = 0; i < 6u; i++) {
        const char c = s[i];
        const uint32_t d = c >= '0' && c <= '9' ? (uint32_t)(c - '0') : c >= 'A' && c <= 'F' ? (uint32_t)(c - 'A' + 10) : c >= 'a' && c <= 'f' ? (uint32_t)(c - 'a' + 10) : 16u;
        if (d > 15u) {
            return false;
        }
        *v = *v << 4 | d;
    }
    return true;
}

/* False: there is no room for it. A colour that is there already stays as it is. */
static bool add(uint32_t was, uint32_t is)
{
    const uint32_t key = was | THERE;
    uint32_t at = place(key);
    for (uint32_t i = 0; i < 8u; i++, at = (at + 1u) % O2N_TINT_PLACES) {
        if (g_t[2u * at] == key) {
            return true;
        }
        if (!g_t[2u * at]) {
            if (g_n >= O2N_TINT_MOST) {
                return false;
            }
            g_t[2u * at] = key;
            g_t[2u * at + 1u] = is;
            g_n++;
            return true;
        }
    }
    return false;
}

/* --- what materials are fed with (matfeed.h) ------------------------------ */

const O2nFeed *g_o2n_feed;
const uint64_t *g_o2n_feed_of;
uint32_t g_o2n_feeds, g_o2n_feed_ofs;
#define FEED_MOST 4096u /* less than 0xffff */

typedef struct {
    uint64_t name, of;
    float v[4];
    uint32_t vector;
} Fed;
static Fed *g_f;
static uint32_t g_fn, g_fcap;

static uint64_t name(const char *s)
{
    uint64_t h = O2N_NAME_SEED;
    for (; *s; s++) {
        h = o2n_name_step(h, (uint8_t)*s);
    }
    return h;
}

/* l: behind "material<tab>". */
static bool feed(char *l)
{
    char *const p = strchr(l, '\t'), *const v = p ? strchr(p + 1, '\t') : NULL;
    if (!v || p == l || v == p + 1) {
        return false;
    }
    *p = *v = 0;
    Fed f = {.name = name(p + 1), .of = name(l)};
    uint32_t n = 0;
    for (char *s = v + 1; n < 4u; n++) {
        char *e = NULL;
        const float x = strtof(s, &e);
        if (e == s || !(x > -1e9f && x < 1e9f)) {
            break;
        }
        f.v[n] = x;
        s = e;
    }
    if (n != 1u && n != 4u) {
        return false;
    }
    f.vector = n == 4u;
    for (uint32_t i = 0; i < g_fn; i++) {
        if (g_f[i].name == f.name && g_f[i].of == f.of && g_f[i].vector == f.vector) {
            return true; /* a mod before this one has it */
        }
    }
    if (g_fn == g_fcap) {
        Fed *const g = g_fcap < FEED_MOST ? realloc(g_f, (g_fcap + 256u) * sizeof(*g)) : NULL;
        if (!g) {
            return false;
        }
        g_f = g;
        g_fcap += 256u;
    }
    g_f[g_fn++] = f;
    return true;
}

static int by_whose(const void *a, const void *b)
{
    const uint64_t x = ((const Fed *)a)->of, y = ((const Fed *)b)->of;
    return x < y ? -1 : x > y;
}

static int by_name(const void *a, const void *b)
{
    const uint64_t x = ((const O2nFeed *)a)->name, y = ((const O2nFeed *)b)->name;
    return x < y ? -1 : x > y;
}

static void feeds_ready(void)
{
    O2nFeed *const f = g_fn ? malloc(g_fn * sizeof(*f)) : NULL;
    uint64_t *const of = f ? malloc(g_fn * sizeof(*of)) : NULL;
    if (of) {
        uint32_t n = 0;
        qsort(g_f, g_fn, sizeof(*g_f), by_whose);
        for (uint32_t i = 0; i < g_fn; i++) {
            if (!n || of[n - 1u] != g_f[i].of) {
                of[n++] = g_f[i].of;
            }
            f[i] = (O2nFeed){.name = g_f[i].name, .of = n - 1u, .vector = g_f[i].vector, .v = {g_f[i].v[0], g_f[i].v[1], g_f[i].v[2], g_f[i].v[3]}};
        }
        qsort(f, g_fn, sizeof(*f), by_name);
        g_o2n_feed = f;
        g_o2n_feed_of = of;
        g_o2n_feed_ofs = n;
        __atomic_store_n(&g_o2n_feeds, g_fn, __ATOMIC_RELEASE);
        O2N_INFO("colours: %u values for %u of the game's materials", g_fn, n);
    } else {
        free(f);
    }
    free(g_f);
    g_f = NULL;
}

static void read_list(const char *dir, const char *id)
{
    char path[O2N_PATH_MAX * 2u + 16u], l[256];
    snprintf(path, sizeof(path), "%s/mods/%s/colours.txt", dir, id);
    FILE *const f = fopen(path, "rb");
    if (!f) {
        return;
    }
    if (!fgets(l, sizeof(l), f) || strncmp(l, "colours 1", 9) != 0) {
        O2N_ERR("colours: %s: colours.txt is of another kind", id);
        fclose(f);
        return;
    }
    const uint32_t before = g_n;
    uint32_t bad = 0;
    while (fgets(l, sizeof(l), f)) {
        uint32_t was, is;
        if (strncmp(l, "material\t", 9) == 0) {
            bad += !feed(l + 9);
        } else if (strncmp(l, "rule\t", 5) == 0) {
            g_t[2u * O2N_TINT_PLACES] |= l[5] == '1';
        } else if (hex6(l, &was) && l[6] == '\t' && hex6(l + 7, &is) && (l[13] == '\n' || l[13] == '\r' || !l[13] || strncmp(l + 13, "\tmenu", 5) == 0)) {
            bad += !add(was, is | (l[13] == '\t' ? IN_MENU : 0u));
        } else {
            bad += l[0] != '\n' && l[0] != '\r';
        }
    }
    fclose(f);
    O2N_HEAD("colours: %s: %u of the interface's colours%s", id, g_n - before, g_t[2u * O2N_TINT_PLACES] ? ", and what is blue besides" : "");
    if (bad) {
        O2N_ERR("colours: %s: %u lines of colours.txt are left out", id, bad);
    }
}

void o2n_tint_start(const char *dir)
{
    const char *id;
    for (uint32_t i = 0; i < O2N_MODS_MAX && (id = o2n_mods_live(i)) != NULL; i++) {
        read_list(dir, id);
    }
    feeds_ready();
    if (!g_n && !g_t[2u * O2N_TINT_PLACES]) {
        return;
    }
    g_o2n_tints = 1;
}

const uint8_t *o2n_tint_shader(uint32_t *size)
{
    *size = g_o2n_tints ? tint_vsh_dksh_size : 0u;
    return g_o2n_tints ? tint_vsh_dksh : NULL;
}

const uint32_t *o2n_tint_table(uint32_t *size)
{
    *size = sizeof(g_t);
    return g_o2n_tints ? g_t : NULL;
}

/* turned() of the shader, step for step. */
void o2n_tint(float c[3])
{
    if (!g_o2n_tints || !(c[0] >= 0.0f && c[0] <= 1.0f && c[1] >= 0.0f && c[1] <= 1.0f && c[2] >= 0.0f && c[2] <= 1.0f)) {
        return;
    }
    const uint32_t key = THERE | (uint32_t)(c[0] * 255.0f + 0.5f) << 16 | (uint32_t)(c[1] * 255.0f + 0.5f) << 8 | (uint32_t)(c[2] * 255.0f + 0.5f);
    uint32_t at = place(key);
    for (uint32_t i = 0; i < 8u && g_t[2u * at]; i++, at = (at + 1u) % O2N_TINT_PLACES) {
        if (g_t[2u * at] == key) {
            const uint32_t is = g_t[2u * at + 1u];
            if (is & IN_MENU) {
                return; /* what is drawn by itself is never such a mark */
            }
            c[0] = (float)(is >> 16 & 255u) / 255.0f;
            c[1] = (float)(is >> 8 & 255u) / 255.0f;
            c[2] = (float)(is & 255u) / 255.0f;
            return;
        }
    }
    const float gb = c[1] > c[2] ? c[1] : c[2], most = c[0] > gb ? c[0] : gb, lo = c[1] < c[2] ? c[1] : c[2], least = c[0] < lo ? c[0] : lo, d = most - least;
    if (!g_t[2u * O2N_TINT_PLACES] || c[2] < c[0] || most != gb || d < 0.06f * most || d <= 0.0f) {
        return;
    }
    const float hue = most == c[2] ? 240.0f + 60.0f * (c[0] - c[1]) / d : 120.0f + 60.0f * (c[2] - c[0]) / d;
    if (hue < 160.0f || hue > 262.0f) {
        return;
    }
    float far = (hue - 190.0f) / 10.0f;
    far = far < 0.0f ? 0.0f : far > 1.0f ? 1.0f : far;
    const float s = d / most * (0.33f + 0.67f * far);
    c[0] = most;
    c[1] = most * (1.0f - s + s * 0.7f * (1.0f - far));
    c[2] = most * (1.0f - s + s * 0.35f * far);
}
