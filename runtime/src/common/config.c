#include "o2n/config.h"
#include "o2n/pgate.h"
#include "o2n/upscale.h"
#include "o2n/bisect.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "o2n/log.h"
#include "o2n/util.h"

_Static_assert(sizeof(((O2nGameInfo *)0)->bisect) / sizeof(uint64_t) == O2N_BISECT_MAX,
               "gpu_bisect list size");

static const char *const k_trace[] = {"off", "first", "all"};
static const char *const k_stop[] = {"selftest", "map", "run"};
static const char *const k_level[] = {"error", "info", "debug", "trace"};
static const char *const k_onoff[] = {"off", "on"};

const char *o2n_trace_name(O2nTraceMode m)
{
    return (unsigned)m < 3 ? k_trace[m] : "?";
}

const char *o2n_stop_name(O2nBootStop s)
{
    return (unsigned)s < 3 ? k_stop[s] : "?";
}

const char *o2n_level_name(int level)
{
    return (unsigned)level < 4 ? k_level[level] : level == O2N_LOG_OFF ? "off" : "?";
}

void o2n_config_defaults(O2nConfig *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    /* Set up for playing (user decision 2026-11-22): no logs or traces,
       no overlay, 30 fps with dynamic resolution down to 640x360. The
       upscaler comes from the game's profile (o2n_config_game_defaults). */
    cfg->version = O2N_CONFIG_VERSION;
    cfg->log_level = O2N_LOG_OFF;
    cfg->docked_output = 720;
    cfg->render_w = O2N_OUTPUT_WIDTH;
    cfg->render_h = O2N_OUTPUT_HEIGHT;
    cfg->dynamic = true;
    cfg->floor_w = 640;
    cfg->floor_h = 360;
    cfg->fps_limit = 30;
    cfg->svc_trace = O2N_TRACE_OFF;
    cfg->ipc_trace = O2N_TRACE_OFF;
    cfg->boot_stop = O2N_STOP_RUN;
    cfg->retry_stop = O2N_RETRY_STOP_DEFAULT;
    cfg->overlay = false;
    cfg->video_capture = false;
}

const uint32_t o2n_texture_sizes[O2N_TEXTURE_SIZE_COUNT] = {2048, 1024, 512, 256, 128};

/* "full" (0) or one of o2n_texture_sizes; false otherwise. */
static bool parse_texture_size(const char *v, uint32_t *out)
{
    if (strcmp(v, "full") == 0) {
        *out = 0;
        return true;
    }
    for (uint32_t i = 0; i < O2N_TEXTURE_SIZE_COUNT; i++) {
        char t[8];
        o2n_snprintf(t, sizeof(t), "%u", o2n_texture_sizes[i]);
        if (strcmp(v, t) == 0) {
            *out = o2n_texture_sizes[i];
            return true;
        }
    }
    return false;
}

/* Profile keys the runtime no longer takes, and what replaced them (all
   gone profile keys: scripts/o2n_profile.py GONE_KEYS). */
static const struct {
    const char *key, *why;
} k_gone[] = {
    {"reclaim_own", "the runtime gives back what the game maps itself on its own now"},
    {"gpu_compute_order", "the runtime no longer adds those barriers"},
};

static int gone_index(const char *key)
{
    for (size_t i = 0; i < sizeof(k_gone) / sizeof(k_gone[0]); i++) {
        if (strcmp(key, k_gone[i].key) == 0) {
            return (int)i;
        }
    }
    return -1;
}

const char *o2n_config_gone(uint32_t key, const char **why)
{
    if (key >= sizeof(k_gone) / sizeof(k_gone[0])) {
        key = 0;
    }
    if (why) {
        *why = k_gone[key].why;
    }
    return k_gone[key].key;
}

bool o2n_config_reset(O2nConfig *cfg, const O2nGameInfo *gi, const char *path)
{
    if (remove(path) != 0) {
        FILE *f = fopen(path, "r");
        if (f) {
            fclose(f);
            return false; /* there, and not deleted */
        }
    }
    o2n_config_defaults(cfg);
    if (gi) {
        o2n_config_game_defaults(cfg, gi);
    }
    return true;
}

void o2n_config_game_defaults(O2nConfig *cfg, const O2nGameInfo *gi)
{
    if (!cfg->texture_size_set) {
        cfg->texture_size_set = true;
        cfg->texture_size = gi->texture_size;
    }
    if (!cfg->render_set) {
        cfg->render_set = true;
        if (gi->render_w) {
            cfg->render_w = gi->render_w;
            cfg->render_h = gi->render_h;
        }
    }
    if (!cfg->floor_set) {
        cfg->floor_set = true;
        if (gi->floor_w) {
            cfg->floor_w = gi->floor_w;
            cfg->floor_h = gi->floor_h;
        }
    }
    if (cfg->upscaling_set) {
        return;
    }
    cfg->upscaling_set = true;
    for (uint32_t k = 0; gi->upscale_group[0] && k < gi->option_count; k++) {
        const char *name = gi->option[k].name;
        size_t g = o2n_option_group_len(name);
        if (gi->option[k].default_on && name[g] == ':' &&
            strlen(gi->upscale_group) == g && strncmp(name, gi->upscale_group, g) == 0) {
            o2n_strlcpy(cfg->upscaling, name + g + 1, sizeof(cfg->upscaling));
            return;
        }
    }
}

/* Decimal or 0x hex; the whole string must be a number. */
static bool parse_u64(const char *v, uint64_t *out)
{
    if (!*v || *v == '-') {
        return false;
    }
    char *end = NULL;
    unsigned long long x = strtoull(v, &end, 0);
    if (!end || *end) {
        return false;
    }
    *out = x;
    return true;
}

static int lookup(const char *v, const char *const *names, int count)
{
    for (int i = 0; i < count; i++) {
        if (strcmp(v, names[i]) == 0) {
            return i;
        }
    }
    return -1;
}

static char *trim(char *s)
{
    while (*s == ' ' || *s == '\t') {
        s++;
    }
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) {
        s[--n] = 0;
    }
    return s;
}

/* An option name: letters, digits and '_', 1..O2N_OPTION_NAME_MAX - 1 bytes. */
static bool option_name_valid(const char *v, size_t n)
{
    if (n == 0 || n >= O2N_OPTION_NAME_MAX) {
        return false;
    }
    uint32_t colons = 0;
    for (size_t i = 0; i < n; i++) {
        char c = v[i];
        if (c == ':' && i > 0 && i + 1 < n && ++colons == 1) {
            continue; /* <group>:<value> */
        }
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '_')) {
            return false;
        }
    }
    return true;
}

size_t o2n_option_group_len(const char *name)
{
    const char *colon = strchr(name, ':');
    return colon ? (size_t)(colon - name) : 0;
}

bool o2n_option_same_group(const char *a, const char *b)
{
    size_t n = o2n_option_group_len(a);
    return n && n == o2n_option_group_len(b) && strncmp(a, b, n) == 0;
}

/* The length of the first word of v (up to a space, a tab or the end). */
static size_t word_len(const char *v)
{
    size_t n = 0;
    while (v[n] && v[n] != ' ' && v[n] != '\t') {
        n++;
    }
    return n;
}

/* A pack key: exactly 16 hex digits at v, ended by a space, a tab or the
   end; *end after it. */
static bool parse_key16(const char *v, uint64_t *key, const char **end)
{
    uint64_t k = 0;
    size_t i = 0;
    for (; v[i] && v[i] != ' ' && v[i] != '\t'; i++) {
        char c = v[i];
        int d = c >= '0' && c <= '9'   ? c - '0'
                : c >= 'a' && c <= 'f' ? c - 'a' + 10
                : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                       : -1;
        if (d < 0 || i >= 16) {
            return false;
        }
        k = k << 4 | (uint64_t)d;
    }
    if (i != 16) {
        return false;
    }
    *key = k;
    *end = v + i;
    return true;
}

/* An "@<option> " prefix at *v: false when it names no option declared
   above; else true, with *opt the option's index + 1 (0 without a prefix)
   and *v past the prefix and its blanks. */
static bool parse_option_prefix(const O2nGameInfo *gi, const char **v, uint8_t *opt)
{
    *opt = 0;
    if (**v != '@') {
        return true;
    }
    size_t n = word_len(*v + 1);
    uint32_t k = 0;
    for (uint32_t i = 0; i < gi->option_count; i++) {
        if (strlen(gi->option[i].name) == n && strncmp(gi->option[i].name, *v + 1, n) == 0) {
            k = i + 1;
        }
    }
    if (!k) {
        return false;
    }
    *opt = (uint8_t)k;
    *v += 1 + n;
    while (**v == ' ' || **v == '\t') {
        (*v)++;
    }
    return true;
}

/* "shader_swap = [@<option>] <key> <key> [note]" after the key: true when
   it parses, with the option (index + 1, 0 without one) declared above. */
static bool parse_shader_swap(const O2nGameInfo *gi, const char *v, O2nShaderSwap *sw)
{
    if (!parse_option_prefix(gi, &v, &sw->option)) {
        return false;
    }
    const char *e;
    if (!parse_key16(v, &sw->from, &e) || (*e != ' ' && *e != '\t')) {
        return false;
    }
    while (*e == ' ' || *e == '\t') {
        e++;
    }
    if (!parse_key16(e, &sw->to, &e) || sw->to == sw->from) {
        return false;
    }
    return *e == 0 || *e == ' ' || *e == '\t'; /* then a note */
}

/* "shader_depth_off = [@<option>] <key> [note]" after the key: true when it
   parses, with the option declared above and a key no line before named. */
static bool parse_shader_depth_off(const O2nGameInfo *gi, const char *v, O2nShaderDepthOff *d)
{
    const char *e;
    if (!parse_option_prefix(gi, &v, &d->option) || !parse_key16(v, &d->key, &e) ||
        (*e != 0 && *e != ' ' && *e != '\t')) {
        return false;
    }
    for (uint32_t i = 0; i < gi->shader_depth_off_count; i++) {
        if (gi->shader_depth_off[i].key == d->key) {
            return false;
        }
    }
    return true;
}

/* The option named by the first n bytes of v: its index + 1, 0 if none. */
static uint32_t option_ref(const O2nGameInfo *gi, const char *v, size_t n)
{
    for (uint32_t k = 0; k < gi->option_count; k++) {
        if (strlen(gi->option[k].name) == n && strncmp(gi->option[k].name, v, n) == 0) {
            return k + 1;
        }
    }
    return 0;
}

/* A decimal number of 1..4 digits from *s, 16..4096. */
static bool parse_dim(const char **s, uint16_t *out)
{
    const char *p = *s;
    uint32_t v = 0;
    int digits = 0;
    while (*p >= '0' && *p <= '9' && digits < 5) {
        v = v * 10 + (uint32_t)(*p++ - '0');
        digits++;
    }
    if (digits == 0 || digits > 4 || v < 16 || v > 4096) {
        return false;
    }
    *out = (uint16_t)v;
    *s = p;
    return true;
}

/* A decimal number of 1..3 digits from *s, lo..hi. */
static bool parse_small(const char **s, uint32_t lo, uint32_t hi, uint32_t *out)
{
    const char *p = *s;
    uint32_t v = 0;
    int digits = 0;
    while (*p >= '0' && *p <= '9' && digits < 4) {
        v = v * 10 + (uint32_t)(*p++ - '0');
        digits++;
    }
    if (digits == 0 || digits > 3 || v < lo || v > hi) {
        return false;
    }
    *out = v;
    *s = p;
    return true;
}

/* size_step = <width>x<height>, each 1..512 */
/* cvar_alt's value: "<module>+0x<offset> f32|i32 <a> <b>"; the floats as strtof reads them, the integers as strtol
   (base 0: decimal or 0x hex). */
static bool cvar_alt_parse(const char *v, O2nCvarAlt *c)
{
    memset(c, 0, sizeof(*c));
    size_t n = 0;
    while ((v[n] >= 'a' && v[n] <= 'z') || (v[n] >= 'A' && v[n] <= 'Z') || (v[n] >= '0' && v[n] <= '9')) {
        n++;
    }
    if (n == 0 || n >= sizeof(c->module) || v[n] != '+' || v[n + 1] != '0' || (v[n + 2] != 'x' && v[n + 2] != 'X')) {
        return false;
    }
    const char h = v[n + 3];
    if (!((h >= '0' && h <= '9') || (h >= 'a' && h <= 'f') || (h >= 'A' && h <= 'F'))) {
        return false;
    }
    memcpy(c->module, v, n);
    char *end;
    const unsigned long long off = strtoull(v + n + 1, &end, 16);
    if (off > 0xffffffffull || (off & 3u) || (*end != ' ' && *end != '\t')) {
        return false;
    }
    c->offset = (uint32_t)off;
    const char *s = end;
    while (*s == ' ' || *s == '\t') {
        s++;
    }
    if ((s[0] != 'f' && s[0] != 'i') || s[1] != '3' || s[2] != '2' || (s[3] != ' ' && s[3] != '\t')) {
        return false;
    }
    c->is_float = s[0] == 'f';
    s += 3;
    uint32_t w[2];
    for (int k = 0; k < 2; k++) {
        while (*s == ' ' || *s == '\t') {
            s++;
        }
        if (!*s) {
            return false;
        }
        if (c->is_float) {
            const float f = strtof(s, &end);
            memcpy(&w[k], &f, sizeof(w[k]));
        } else {
            const long long i = strtoll(s, &end, 0);
            if (i < -2147483648ll || i > 4294967295ll) {
                return false;
            }
            w[k] = (uint32_t)i;
        }
        if (end == s || (*end && *end != ' ' && *end != '\t')) {
            return false;
        }
        s = end;
    }
    while (*s == ' ' || *s == '\t') {
        s++;
    }
    if (*s || w[0] == w[1]) {
        return false;
    }
    c->a = w[0];
    c->b = w[1];
    return true;
}

static bool parse_scene_step(const char *val, O2nGameInfo *gi)
{
    uint32_t w, h;
    const char *d = val;
    if (gi->scene_step_w || !parse_small(&d, 1, 512, &w) || *d++ != 'x' ||
        !parse_small(&d, 1, 512, &h) || *d) {
        return false;
    }
    gi->scene_step_w = (uint16_t)w;
    gi->scene_step_h = (uint16_t)h;
    return true;
}

/* <width>x<height>, each 16..4096, and nothing after it. */
static bool parse_wxh(const char *v, uint16_t *w, uint16_t *h)
{
    return parse_dim(&v, w) && *v++ == 'x' && parse_dim(&v, h) && !*v;
}

/* scene_size = <module>+0x<offset> 0x<old> 0x<new> <value> [note] */
static bool parse_scene_site(const char *val, O2nSceneSite *out)
{
    memset(out, 0, sizeof(*out));
    /* The value is the fourth word: take it out, so the note keeps its full
       length, and parse the rest as a patch line. */
    char line[640];
    o2n_strlcpy(line, val, sizeof(line));
    char *v = line;
    for (int w = 0; w < 3; w++) {
        while (*v == ' ' || *v == '\t') {
            v++;
        }
        v += word_len(v);
    }
    while (*v == ' ' || *v == '\t') {
        v++;
    }
    char value[24];
    size_t n = word_len(v);
    if (n == 0 || n >= sizeof(value)) {
        return false;
    }
    memcpy(value, v, n);
    value[n] = 0;
    memmove(v, v + n, strlen(v + n) + 1);
    if (!o2n_patch_parse(line, &out->site)) {
        return false;
    }
    /* A rank suffix: -<rank>/<ranks>. */
    char *dash = memchr(value, '-', n);
    if (dash) {
        const char *r = dash + 1;
        uint32_t rank, ranks;
        if (!parse_small(&r, 0, O2N_SCENE_RANK_MAX, &rank) || *r++ != '/' ||
            !parse_small(&r, 1, O2N_SCENE_RANK_MAX, &ranks) || *r || rank > ranks) {
            return false;
        }
        out->rank = (uint8_t)rank;
        out->ranks = (uint8_t)ranks;
        n = (size_t)(dash - value);
        *dash = 0;
    }
    static const struct {
        const char *name;
        uint8_t mode, height;
    } k_values[] = {
        {"handheld.w", O2N_SCENE_HANDHELD, 0},
        {"handheld.h", O2N_SCENE_HANDHELD, 1},
        {"docked.w", O2N_SCENE_DOCKED, 0},
        {"docked.h", O2N_SCENE_DOCKED, 1},
        {"fps", O2N_SCENE_FPS, 0},
    };
    bool found = n == 5 && strncmp(value, "fixed", 5) == 0;
    if (!found && n == 3 && strncmp(value, "dyn", 3) == 0) {
        out->mode = O2N_SCENE_DYN;
        found = true;
    }
    if (!found && n == 8 && (strcmp(value, "floor.lo") == 0 || strcmp(value, "floor.hi") == 0)) {
        out->mode = O2N_SCENE_FLOOR;
        out->half = value[7] == 'i';
        found = true;
    }
    if (!found && n == 7 && (strcmp(value, "live.lo") == 0 || strcmp(value, "live.hi") == 0)) {
        out->mode = O2N_SCENE_LIVE;
        out->half = value[6] == 'i';
        found = true;
    }
    for (size_t i = 0; !found && i < sizeof(k_values) / sizeof(k_values[0]); i++) {
        size_t len = strlen(k_values[i].name);
        if ((n == len || (n == len + 1 && value[len] == 'f')) &&
            strncmp(value, k_values[i].name, len) == 0) {
            out->mode = k_values[i].mode;
            out->height = k_values[i].height;
            out->as_float = n == len + 1;
            found = true;
        }
    }
    bool sized = out->mode == O2N_SCENE_HANDHELD || out->mode == O2N_SCENE_DOCKED;
    if (!found || (dash && !sized)) {
        return false;
    }
    /* A branch (b:/bl:) only as a word written as is: the runtime builds
       the others from the sizes or the fps limit. */
    if (out->site.branch && out->mode != O2N_SCENE_FIXED && out->mode != O2N_SCENE_DYN) {
        return false;
    }
    if (out->mode == O2N_SCENE_LIVE) {
        /* Half of an address: a data word, written whole. */
        return out->site.new_word == 0;
    }
    if (out->mode == O2N_SCENE_FLOOR) {
        /* Half of a float built in two moves: a movz or movk (32 or 64
           bit) at shift 0 for the low half, 16 for the high one. No data
           word. */
        uint32_t w = out->site.new_word;
        uint32_t op = w & 0x7f800000;
        return (op == 0x52800000 || op == 0x72800000) && ((w >> 21) & 3) == out->half;
    }
    if (out->mode != O2N_SCENE_FIXED && out->mode != O2N_SCENE_DYN && out->site.new_word != 0) {
        /* A movz (32 or 64 bit) whose shift fits the value: 0 for a size,
           16 for the top half of a float. For a size also a movk at its own
           shift: the size goes into that half of a register built in parts
           (width | height << 32, say). (0: a data word.) */
        uint32_t w = out->site.new_word;
        uint32_t hw = (w >> 21) & 3;
        bool movz = (w & 0x7f800000) == 0x52800000;
        bool movk = (w & 0x7f800000) == 0x72800000 && ((w >> 31) || hw < 2);
        if (out->as_float ? !(movz && hw == 1) : !((movz && hw == 0) || (movk && sized))) {
            return false;
        }
    }
    return true;
}

bool o2n_config_set_option(O2nConfig *cfg, const char *name, bool on)
{
    if (!option_name_valid(name, strlen(name))) {
        return false;
    }
    for (uint32_t k = 0; k < cfg->option_count; k++) {
        if (strcmp(cfg->option_name[k], name) == 0) {
            cfg->option_on[k] = on;
            return true;
        }
    }
    if (cfg->option_count >= O2N_OPTION_MAX) {
        return false;
    }
    o2n_strlcpy(cfg->option_name[cfg->option_count], name, O2N_OPTION_NAME_MAX);
    cfg->option_on[cfg->option_count++] = on;
    return true;
}

bool o2n_config_load(O2nConfig *cfg, const char *path)
{
    o2n_config_defaults(cfg);
    FILE *f = fopen(path, "r");
    if (!f) {
        return true;
    }
    char line[640];
    while (fgets(line, sizeof(line), f)) {
        char *s = trim(line);
        if (!*s || *s == '#' || *s == ';') {
            continue;
        }
        char *eq = strchr(s, '=');
        if (!eq) {
            continue;
        }
        *eq = 0;
        char *key = trim(s);
        char *val = trim(eq + 1);
        int i;
        uint64_t u;
        uint32_t u32;
        uint16_t w, h;
        if (strcmp(key, "docked_output") == 0) {
            if (strcmp(val, "1080") == 0 || strcmp(val, "720") == 0) {
                cfg->docked_output = val[0] == '1' ? 1080u : 720u;
            }
        } else if (strcmp(key, "render") == 0 && parse_wxh(val, &w, &h)) {
            cfg->render_w = w;
            cfg->render_h = h;
            cfg->render_set = true;
        } else if (strcmp(key, "dynamic_floor") == 0 && parse_wxh(val, &w, &h)) {
            cfg->floor_w = w;
            cfg->floor_h = h;
            cfg->floor_set = true;
        } else if (strcmp(key, "dynamic") == 0 && (i = lookup(val, k_onoff, 2)) >= 0) {
            cfg->dynamic = i == 1;
        } else if (strcmp(key, "texture_size") == 0 && parse_texture_size(val, &u32)) {
            cfg->texture_size = u32;
            cfg->texture_size_set = true;
        } else if (strcmp(key, "upscaling") == 0) {
            /* none, or the value part of an upscale group member's name. */
            size_t n = strlen(val);
            if (strcmp(val, "none") == 0) {
                cfg->upscaling[0] = 0;
                cfg->upscaling_set = true;
            } else if (option_name_valid(val, n) && !strchr(val, ':')) {
                memcpy(cfg->upscaling, val, n + 1);
                cfg->upscaling_set = true;
            }
        } else if (strcmp(key, "retry_stop") == 0) {
            if (strcmp(val, "off") == 0) {
                cfg->retry_stop = 0;
            } else if (parse_u64(val, &u) && u <= O2N_RETRY_STOP_MAX) {
                cfg->retry_stop = (uint32_t)u;
            }
        } else if (strcmp(key, "log_level") == 0 && strcmp(val, "off") == 0) {
            cfg->log_level = O2N_LOG_OFF;
        } else if (strcmp(key, "log_level") == 0 && (i = lookup(val, k_level, 4)) >= 0) {
            cfg->log_level = i;
        } else if (strcmp(key, "svc_trace") == 0 && (i = lookup(val, k_trace, 3)) >= 0) {
            cfg->svc_trace = (O2nTraceMode)i;
        } else if (strcmp(key, "ipc_trace") == 0 && (i = lookup(val, k_trace, 3)) >= 0) {
            cfg->ipc_trace = (O2nTraceMode)i;
        } else if (strcmp(key, "boot_stop") == 0 && (i = lookup(val, k_stop, 3)) >= 0) {
            cfg->boot_stop = (O2nBootStop)i;
        } else if (strcmp(key, "overlay") == 0 && (i = lookup(val, k_onoff, 2)) >= 0) {
            cfg->overlay = i == 1;
        } else if (strcmp(key, "video_capture") == 0 && (i = lookup(val, k_onoff, 2)) >= 0) {
            cfg->video_capture = i == 1;
        } else if (strcmp(key, "diagnostics") == 0 && (i = lookup(val, k_onoff, 2)) >= 0) {
            cfg->diagnostics = i == 1;
        } else if (strcmp(key, "draw_timing") == 0 && (i = lookup(val, k_onoff, 2)) >= 0) {
            cfg->draw_timing = i == 1;
        } else if (strcmp(key, "draw_dump_sticks") == 0 && (i = lookup(val, k_onoff, 2)) >= 0) {
            cfg->draw_dump_sticks = i == 1;
        } else if (strcmp(key, "save_commit") == 0 && (i = lookup(val, k_onoff, 2)) >= 0) {
            cfg->save_commit_off = i == 0;
        } else if (strcmp(key, "save_dir") == 0 && val[0] && strlen(val) < sizeof(cfg->save_dir) &&
                   strspn(val, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_") == strlen(val)) {
            memcpy(cfg->save_dir, val, strlen(val) + 1);
        } else if (strcmp(key, "fps_limit") == 0) {
            uint64_t n;
            if (strcmp(val, "off") == 0) {
                cfg->fps_limit = 0;
            } else if (parse_u64(val, &n) && n >= O2N_FPS_LIMIT_MIN && n <= O2N_FPS_LIMIT_MAX) {
                cfg->fps_limit = (uint32_t)n;
            }
        } else if (strcmp(key, "option") == 0) {
            /* option = <name> on|off; anything else is ignored. */
            size_t n = word_len(val);
            char name[O2N_OPTION_NAME_MAX];
            if (option_name_valid(val, n)) {
                memcpy(name, val, n);
                name[n] = 0;
                if ((i = lookup(trim(val + n), k_onoff, 2)) >= 0) {
                    o2n_config_set_option(cfg, name, i == 1);
                }
            }
        }
    }
    fclose(f);
    return true;
}

bool o2n_config_save(const O2nConfig *cfg, const char *path)
{
    FILE *f = fopen(path, "w");
    if (!f) {
        return false;
    }
    fprintf(f, "# Ounce2NX game settings. Written by the settings app.\n");
    fprintf(f, "version = %d\n", O2N_CONFIG_VERSION);
    fprintf(f, "log_level = %s\n", o2n_level_name(cfg->log_level));
    fprintf(f, "svc_trace = %s\n", o2n_trace_name(cfg->svc_trace));
    fprintf(f, "ipc_trace = %s\n", o2n_trace_name(cfg->ipc_trace));
    fprintf(f, "boot_stop = %s\n", o2n_stop_name(cfg->boot_stop));
    if (cfg->retry_stop) {
        fprintf(f, "retry_stop = %u\n", cfg->retry_stop);
    } else {
        fprintf(f, "retry_stop = off\n");
    }
    fprintf(f, "overlay = %s\n", k_onoff[cfg->overlay ? 1 : 0]);
    fprintf(f, "video_capture = %s\n", k_onoff[cfg->video_capture ? 1 : 0]);
    fprintf(f, "render = %ux%u\n", cfg->render_w, cfg->render_h);
    fprintf(f, "upscaling = %s\n", cfg->upscaling[0] ? cfg->upscaling : "none");
    fprintf(f, "dynamic = %s\n", k_onoff[cfg->dynamic ? 1 : 0]);
    fprintf(f, "dynamic_floor = %ux%u\n", cfg->floor_w, cfg->floor_h);
    if (cfg->texture_size) {
        fprintf(f, "texture_size = %u\n", cfg->texture_size);
    } else {
        fprintf(f, "texture_size = full\n");
    }
    if (cfg->docked_output == 1080) {
        /* Not in the settings app: written only when set by hand. */
        fprintf(f, "docked_output = 1080\n");
    }
    if (cfg->fps_limit) {
        fprintf(f, "fps_limit = %u\n", cfg->fps_limit);
    } else {
        fprintf(f, "fps_limit = off\n");
    }
    fprintf(f, "diagnostics = %s\n", k_onoff[cfg->diagnostics ? 1 : 0]);
    fprintf(f, "draw_timing = %s\n", k_onoff[cfg->draw_timing ? 1 : 0]);
    fprintf(f, "draw_dump_sticks = %s\n", k_onoff[cfg->draw_dump_sticks ? 1 : 0]);
    if (cfg->save_commit_off) {
        fprintf(f, "save_commit = off\n");
    }
    if (cfg->save_dir[0]) {
        fprintf(f, "save_dir = %s\n", cfg->save_dir);
    }
    for (uint32_t k = 0; k < cfg->option_count; k++) {
        fprintf(f, "option = %s %s\n", cfg->option_name[k], k_onoff[cfg->option_on[k] ? 1 : 0]);
    }
    bool ok = fflush(f) == 0;
    return fclose(f) == 0 && ok;
}

/* A language code as the system writes them ("en-US", "ja", "zh-Hans"):
   letters, digits and '-', starting with a letter, at most 7 bytes. */
/* present_gate = <module>+0x<offset> 0x<word there> w<n> [max<k>] [note]: the entry
   form of a patch line, then the register (w0..w15, or x0..x15: the ones the
   probe veneer puts back from what the runtime wrote) at the start of what
   would be the note. */
/* A hook line's register at the start of n (what the entry form left as the
   note): one of kinds ("wx" or "x") and 0..15, the ones the probe veneer puts
   back from what the runtime wrote. *used: the bytes up to what follows,
   blanks included. */
static bool hook_reg_parse(const char *n, const char *kinds, uint32_t *reg, uint32_t *used)
{
    if (!n[0] || !strchr(kinds, n[0]) || n[1] < '0' || n[1] > '9') {
        return false;
    }
    uint32_t r = (uint32_t)(n[1] - '0'), u = 2;
    if (n[2] >= '0' && n[2] <= '9') {
        r = r * 10u + (uint32_t)(n[2] - '0');
        u = 3;
    }
    if (r > 15 || (n[u] && n[u] != ' ' && n[u] != '\t')) {
        return false;
    }
    while (n[u] == ' ' || n[u] == '\t') {
        u++;
    }
    *reg = r;
    *used = u;
    return true;
}

/* The line of a hook with a register and a most: the entry form, the
   register (one of kinds) and max<k> (1 to O2N_PGATE_KMAX; 0 when not
   given) at the start of what would be the note. */
static bool hook_max_parse(const char *val, const char *kinds, O2nPatch *out, uint8_t *reg_out,
                           uint8_t *kmax_out)
{
    O2nPatch p;
    if (!o2n_patch_parse_entry(val, &p)) {
        return false;
    }
    const char *n = p.note;
    uint32_t reg, used;
    if (!hook_reg_parse(n, kinds, &reg, &used)) {
        return false;
    }
    uint32_t kmax = 0;
    if (n[used] == 'm' && n[used + 1] == 'a' && n[used + 2] == 'x') {
        char d = n[used + 3], after = n[used + 4];
        if (d < '1' || d > '0' + (char)O2N_PGATE_KMAX || (after && after != ' ' && after != '\t')) {
            return false;
        }
        kmax = (uint32_t)(d - '0');
        used += 4;
        while (n[used] == ' ' || n[used] == '\t') {
            used++;
        }
    }
    char rest[O2N_PATCH_NOTE_MAX];
    o2n_strlcpy(rest, n + used, sizeof(rest));
    o2n_strlcpy(p.note, rest, sizeof(p.note));
    *out = p;
    *reg_out = (uint8_t)reg;
    *kmax_out = (uint8_t)kmax;
    return true;
}

/* max<n>: the most frames a shown one may end. */
static bool present_gate_parse(const char *val, O2nGameInfo *gi)
{
    return hook_max_parse(val, "wx", &gi->present_gate, &gi->present_gate_reg,
                          &gi->present_gate_kmax);
}

/* frame_steps = <module>+0x<offset> 0x<word there> x<n> [max<k>] [note]: the
   whole register is written, so only x. max<n>: the most steps of a frame. */
static bool frame_steps_parse(const char *val, O2nGameInfo *gi)
{
    return hook_max_parse(val, "x", &gi->frame_steps, &gi->frame_steps_reg,
                          &gi->frame_steps_kmax);
}

/* One word of a hold at *pp: name, a blank, then a percent with at most one
   decimal (1 to 300) as per mille, and with n a / and a count (1 to 255).
   Then blanks. */
static bool hold_word(const char **pp, const char *name, uint32_t *pm, uint32_t *n)
{
    const char *q = *pp;
    size_t len = strlen(name);
    if (strncmp(q, name, len) != 0 || (q[len] != ' ' && q[len] != '\t')) {
        return false;
    }
    q += len;
    while (*q == ' ' || *q == '\t') {
        q++;
    }
    uint32_t v = 0, digits = 0;
    while (*q >= '0' && *q <= '9' && digits < 4) {
        v = v * 10u + (uint32_t)(*q++ - '0');
        digits++;
    }
    if (!digits) {
        return false;
    }
    v *= 10u;
    if (*q == '.') {
        q++;
        if (*q < '0' || *q > '9') {
            return false;
        }
        v += (uint32_t)(*q++ - '0');
    }
    if (v < 10 || v > 3000) {
        return false;
    }
    *pm = v;
    if (n) {
        if (*q++ != '/') {
            return false;
        }
        uint32_t c = 0, cd = 0;
        while (*q >= '0' && *q <= '9' && cd < 3) {
            c = c * 10u + (uint32_t)(*q++ - '0');
            cd++;
        }
        if (!cd || c < 1 || c > 255) {
            return false;
        }
        *n = c;
    }
    if (*q && *q != ' ' && *q != '\t') {
        return false;
    }
    while (*q == ' ' || *q == '\t') {
        q++;
    }
    *pp = q;
    return true;
}

/* Whether q starts with the word w (then a blank or the end). */
static bool word_at(const char *q, const char *w)
{
    size_t n = strlen(w);
    return strncmp(q, w, n) == 0 && (q[n] == ' ' || q[n] == '\t' || !q[n]);
}

/* scene_gpu_time = <module>+0x<offset> 0x<word there> x<n>
   [over <p>/<n> under <p>/<n> hold <p>] [note]: the entry form of a patch
   line, the 64-bit register (x0..x15) that holds the frame's GPU time in
   nanoseconds, then the controller's hold (o2n/config.h). */
static bool scene_gpu_time_parse(const char *val, O2nGameInfo *gi)
{
    O2nPatch p;
    uint32_t reg, used;
    if (!o2n_patch_parse_entry(val, &p) || !hook_reg_parse(p.note, "x", &reg, &used)) {
        return false;
    }
    const char *q = p.note + used;
    uint32_t over = 0, over_n = 0, under = 0, under_n = 0, hold = 0;
    if (word_at(q, "over")) {
        if (!hold_word(&q, "over", &over, &over_n) || !hold_word(&q, "under", &under, &under_n) ||
            !hold_word(&q, "hold", &hold, NULL) || !(under < hold && hold < over) ||
            word_at(q, "over") || word_at(q, "under") || word_at(q, "hold")) {
            return false;
        }
    } else if (word_at(q, "under") || word_at(q, "hold")) {
        return false; /* a hold starts with over */
    }
    char rest[O2N_PATCH_NOTE_MAX];
    o2n_strlcpy(rest, q, sizeof(rest));
    o2n_strlcpy(p.note, rest, sizeof(p.note));
    gi->scene_gpu_time = p;
    gi->scene_gpu_time_reg = (uint8_t)reg;
    gi->scene_gpu_over = (uint16_t)over;
    gi->scene_gpu_under = (uint16_t)under;
    gi->scene_gpu_hold = (uint16_t)hold;
    gi->scene_gpu_over_n = (uint8_t)over_n;
    gi->scene_gpu_under_n = (uint8_t)under_n;
    return true;
}

static bool language_valid(const char *v)
{
    size_t n = strlen(v);
    if (n == 0 || n > 7 || !((v[0] >= 'a' && v[0] <= 'z') || (v[0] >= 'A' && v[0] <= 'Z'))) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        char c = v[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '-')) {
            return false;
        }
    }
    return true;
}

/* A romfs_hide value: a relative path with non-empty components, no "." or
   "..", that fits. */
static bool romfs_hide_valid(const char *v)
{
    size_t n = strlen(v);
    if (n == 0 || n >= O2N_ROMFS_HIDE_LEN || v[0] == '/' || v[n - 1] == '/') {
        return false;
    }
    const char *c = v;
    while (*c) {
        const char *e = strchr(c, '/');
        size_t len = e ? (size_t)(e - c) : strlen(c);
        if (len == 0 || (len == 1 && c[0] == '.') || (len == 2 && c[0] == '.' && c[1] == '.')) {
            return false;
        }
        c += len + (e ? 1 : 0);
    }
    return true;
}

bool o2n_game_info_load(O2nGameInfo *gi, const char *path)
{
    memset(gi, 0, sizeof(*gi));
    gi->memory = O2N_MEMORY_LAZY;
    gi->lazy_heap_mib = O2N_LAZY_HEAP_MIB_DEFAULT;
    gi->lazy_chunk_kib = O2N_LAZY_CHUNK_KIB_DEFAULT;
    gi->gs_fold = O2N_GS_FOLD_ON;
    gi->sync_cb_fence = 1;
    {
        /* (sf124) gpu_sun_gate_steps' default: the threshold no higher than 0.15, which keeps the lamps' shadows of the
           room's chair (exp254: 0.25 takes it, and the count cannot see the lamps); one cascade last, at 0.15, where the
           count does see what it lets through (exp254: the window side lighter) */
        static const float k_rt[] = {0.06f, 0.10f, 0.15f, 0.15f};
        static const int32_t k_casc[] = {-1, -1, -1, 1};
        _Static_assert(sizeof(k_rt) / sizeof(k_rt[0]) <= O2N_SUN_GATE_STEPS, "the default steps fit");
        gi->sun_gate_n = sizeof(k_rt) / sizeof(k_rt[0]);
        memcpy(gi->sun_gate_rt, k_rt, sizeof(k_rt));
        memcpy(gi->sun_gate_casc, k_casc, sizeof(k_casc));
    }
    FILE *f = fopen(path, "r");
    if (!f) {
        return false;
    }
    char line[640];
    uint32_t lineno = 0, keep_line = 0;
    while (fgets(line, sizeof(line), f)) {
        lineno++;
        char *s = trim(line);
        if (!*s || *s == '#' || *s == ';') {
            continue;
        }
        char *eq = strchr(s, '=');
        if (!eq) {
            continue;
        }
        *eq = 0;
        char *key = trim(s);
        char *val = trim(eq + 1);
        uint64_t u;
        if (strcmp(key, "title_id") == 0 && parse_u64(val, &u)) {
            gi->title_id = u;
        } else if (strcmp(key, "name") == 0) {
            o2n_strlcpy(gi->name, val, sizeof(gi->name));
        } else if (strcmp(key, "option") == 0) {
            /* option = <name> on|off <label> */
            size_t n = word_len(val);
            char *rest = trim(val + n);
            size_t m = word_len(rest);
            int on = -1;
            if (m == 2 && strncmp(rest, "on", 2) == 0) {
                on = 1;
            } else if (m == 3 && strncmp(rest, "off", 3) == 0) {
                on = 0;
            }
            const char *label = trim(rest + m);
            bool dup = false;
            char name[O2N_OPTION_NAME_MAX];
            o2n_strlcpy(name, val, n < sizeof(name) ? n + 1 : sizeof(name));
            for (uint32_t k = 0; k < gi->option_count; k++) {
                dup |= strlen(gi->option[k].name) == n && strncmp(gi->option[k].name, val, n) == 0;
                /* One member of a group at most is on by default. */
                dup |= on == 1 && gi->option[k].default_on &&
                       o2n_option_same_group(gi->option[k].name, name);
            }
            if (gi->option_count < O2N_OPTION_MAX && option_name_valid(val, n) && on >= 0 &&
                *label && strlen(label) < O2N_OPTION_LABEL_MAX && !dup) {
                O2nOption *o = &gi->option[gi->option_count++];
                memcpy(o->name, val, n);
                o->name[n] = 0;
                o2n_strlcpy(o->label, label, sizeof(o->label));
                o->default_on = on == 1;
            } else if (!gi->option_bad_line) {
                gi->option_bad_line = lineno;
            }
        } else if (strcmp(key, "patch") == 0) {
            /* An "@<option> " prefix: the set, declared by an option line above. */
            uint32_t set = 0;
            bool set_ok = true;
            if (*val == '@') {
                size_t n = word_len(val + 1);
                set_ok = false;
                for (uint32_t k = 0; k < gi->option_count; k++) {
                    if (strlen(gi->option[k].name) == n &&
                        strncmp(gi->option[k].name, val + 1, n) == 0) {
                        set = k + 1;
                        set_ok = true;
                    }
                }
                val = trim(val + 1 + n);
                if (!set_ok && !gi->option_bad_line) {
                    gi->option_bad_line = lineno;
                }
            }
            if (set_ok && gi->patch_count < O2N_PATCH_MAX &&
                o2n_patch_parse(val, &gi->patch[gi->patch_count])) {
                gi->patch[gi->patch_count++].option = (uint8_t)set;
            } else if (gi->patch_bad++ == 0) {
                gi->patch_bad_line = lineno;
            }
        } else if (strcmp(key, "code") == 0) {
            if (!o2n_code_parse(val, &gi->code) && !gi->code_bad_line) {
                gi->code_bad_line = lineno;
            }
        } else if (strcmp(key, "size") == 0) {
            if (!gi->size_old_line) {
                gi->size_old_line = lineno;
            }
        } else if (strcmp(key, "size_step") == 0) {
            if (!parse_scene_step(val, gi) && !gi->scene_bad_line) {
                gi->scene_bad_line = lineno;
            }
        } else if (strcmp(key, "scene_aim") == 0) {
            const char *d = val;
            uint32_t a;
            if (gi->scene_aim || !parse_small(&d, 50, 100, &a) || *d) {
                if (!gi->scene_bad_line) {
                    gi->scene_bad_line = lineno;
                }
            } else {
                gi->scene_aim = (uint8_t)a;
            }
        } else if (strcmp(key, "scene_size") == 0) {
            if (gi->scene_site_count < O2N_SCENE_SITE_MAX &&
                parse_scene_site(val, &gi->scene_site[gi->scene_site_count])) {
                gi->scene_site_count++;
            } else if (!gi->scene_bad_line) {
                gi->scene_bad_line = lineno;
            }
        } else if (strcmp(key, "memory") == 0) {
            if (strcmp(val, "lazy") == 0) {
                gi->memory = O2N_MEMORY_LAZY;
            } else if (strcmp(val, "real") == 0) {
                gi->memory = O2N_MEMORY_REAL;
            } else if (!gi->mem_bad_line) {
                gi->mem_bad_line = lineno;
            }
        } else if (strcmp(key, "lazy_report") == 0) {
            if (strcmp(val, "real") == 0) {
                gi->lazy_report_real = true;
            } else if (strcmp(val, "lazy") == 0) {
                gi->lazy_report_real = false;
            } else if (!gi->mem_bad_line) {
                gi->mem_bad_line = lineno;
            }
        } else if (strcmp(key, "lazy_heap_mib") == 0) {
            if (parse_u64(val, &u) && u >= O2N_LAZY_HEAP_MIB_MIN && u <= O2N_LAZY_HEAP_MIB_MAX &&
                u % 2 == 0) {
                gi->lazy_heap_mib = (uint32_t)u;
            } else if (!gi->mem_bad_line) {
                gi->mem_bad_line = lineno;
            }
        } else if (gone_index(key) >= 0) {
            if (!gi->gone_line) {
                gi->gone_line = lineno;
                gi->gone_key = (uint32_t)gone_index(key);
            }
        } else if (strcmp(key, "handheld_clocks") == 0) {
            static const char *const k_clk[] = {"retail", "memory_1600", "system"};
            int c = lookup(val, k_clk, 3);
            if (c >= 0) {
                gi->handheld_clocks = (O2nHandheldClocks)c;
            } else if (!gi->clocks_bad_line) {
                gi->clocks_bad_line = lineno;
            }
        } else if (strcmp(key, "lazy_chunk_kib") == 0) {
            if (parse_u64(val, &u) && u >= 4 && u <= 2048 && (u & (u - 1)) == 0) {
                gi->lazy_chunk_kib = (uint32_t)u;
            } else if (!gi->mem_bad_line) {
                gi->mem_bad_line = lineno;
            }
        } else if (strcmp(key, "romfs_hide") == 0) {
            if (gi->romfs_hide_count < O2N_ROMFS_HIDE_MAX && romfs_hide_valid(val)) {
                o2n_strlcpy(gi->romfs_hide[gi->romfs_hide_count++], val, O2N_ROMFS_HIDE_LEN);
            } else if (!gi->romfs_hide_bad_line) {
                gi->romfs_hide_bad_line = lineno;
            }
        } else if (strcmp(key, "language") == 0) {
            if (language_valid(val)) {
                o2n_strlcpy(gi->language, val, sizeof(gi->language));
            } else if (!gi->language_bad_line) {
                gi->language_bad_line = lineno;
            }
        } else if (strcmp(key, "game_log") == 0) {
            if (gi->game_log_count < O2N_GAME_LOG_MAX &&
                o2n_patch_parse_entry(val, &gi->game_log[gi->game_log_count])) {
                gi->game_log_count++;
            } else if (!gi->game_log_bad_line) {
                gi->game_log_bad_line = lineno;
            }
        } else if (strcmp(key, "probe") == 0) {
            if (gi->probe_count < O2N_PROBE_MAX &&
                o2n_patch_parse_entry(val, &gi->probe[gi->probe_count])) {
                gi->probe_count++;
            } else if (!gi->probe_bad_line) {
                gi->probe_bad_line = lineno;
            }
        } else if (strcmp(key, "present_gate") == 0) {
            if (!gi->has_present_gate && present_gate_parse(val, gi)) {
                gi->has_present_gate = true;
            } else if (!gi->present_gate_bad_line) {
                gi->present_gate_bad_line = lineno;
            }
        } else if (strcmp(key, "frame_steps") == 0) {
            if (!gi->has_frame_steps && frame_steps_parse(val, gi)) {
                gi->has_frame_steps = true;
            } else if (!gi->frame_steps_bad_line) {
                gi->frame_steps_bad_line = lineno;
            }
        } else if (strcmp(key, "present_gate_keep") == 0) {
            keep_line = keep_line ? keep_line : lineno;
            if ((!o2n_bisect_add_keys(val, gi->present_gate_keep, &gi->present_gate_keep_n,
                                      O2N_PGATE_KEEP_MAX) ||
                 !*val) &&
                !gi->present_gate_keep_bad_line) {
                gi->present_gate_keep_bad_line = lineno;
            }
        } else if (strcmp(key, "scene_gpu_time") == 0) {
            if (!gi->has_scene_gpu_time && scene_gpu_time_parse(val, gi)) {
                gi->has_scene_gpu_time = true;
            } else if (!gi->scene_gpu_time_bad_line) {
                gi->scene_gpu_time_bad_line = lineno;
            }
        } else if (strcmp(key, "probe_if") == 0) {
            if (gi->probe_if_count < O2N_PROBE_MAX &&
                o2n_peek_parse_cond(val, &gi->probe_if[gi->probe_if_count])) {
                gi->probe_if_count++;
            } else if (!gi->probe_if_bad_line) {
                gi->probe_if_bad_line = lineno;
            }
        } else if (strcmp(key, "stall_samples") == 0) {
            char *end;
            unsigned long a = strtoul(val, &end, 10);
            unsigned long b = end != val && (*end == ' ' || *end == '\t') ? strtoul(end, &end, 10)
                                                                         : 0;
            while (*end == ' ' || *end == '\t') {
                end++;
            }
            if (*end == 0 && a >= 5 && a < b && b <= 3600 && val[0] >= '0' && val[0] <= '9') {
                gi->stall_sample_s[0] = (uint32_t)a;
                gi->stall_sample_s[1] = (uint32_t)b;
            } else if (!gi->stall_samples_bad_line) {
                gi->stall_samples_bad_line = lineno;
            }
        } else if (strcmp(key, "display_rate_test") == 0 && strcmp(val, "live") == 0) {
            gi->refresh_test[0] = 1u; /* P3R fork (sf122): the rate set from the PC while the game runs (o2n/refresh.h) */
            gi->refresh_test[1] = gi->refresh_test[2] = 0u;
        } else if (strcmp(key, "display_rate_test") == 0) {
            char *end;
            unsigned long v[3] = {0, 0, 0};
            const char *at = val;
            int got = 0;
            while (got < 3 && *at >= '0' && *at <= '9') {
                v[got++] = strtoul(at, &end, 10);
                at = end;
                while (*at == ' ' || *at == '\t') {
                    at++;
                }
            }
            if (got == 3 && *at == 0 && v[0] >= 45 && v[0] <= 60 && v[1] <= 3600 && v[2] >= 5 && v[2] <= 600) {
                gi->refresh_test[0] = (uint32_t)v[0];
                gi->refresh_test[1] = (uint32_t)v[1];
                gi->refresh_test[2] = (uint32_t)v[2];
            } else if (!gi->refresh_test_bad_line) {
                gi->refresh_test_bad_line = lineno;
            }
        } else if (strcmp(key, "cpu_profile") == 0) {
            char *end;
            unsigned long v[3] = {0, 0, 0};
            const char *at = val;
            int got = 0;
            while (got < 3 && *at >= '0' && *at <= '9') {
                v[got++] = strtoul(at, &end, 10);
                at = end;
                while (*at == ' ' || *at == '\t') {
                    at++;
                }
            }
            if (got == 3 && *at == 0 && v[0] <= 3600 && v[1] >= 1 && v[1] <= 600 && v[2] >= 10 &&
                v[2] <= 1000) {
                gi->cpu_profile[0] = (uint32_t)v[0];
                gi->cpu_profile[1] = (uint32_t)v[1];
                gi->cpu_profile[2] = (uint32_t)v[2];
            } else if (!gi->cpu_profile_bad_line) {
                gi->cpu_profile_bad_line = lineno;
            }
        } else if (strcmp(key, "nvn_discard_pool") == 0) {
            char *end;
            unsigned long v = strtoul(val, &end, 10);
            while (*end == ' ' || *end == '\t') {
                end++;
            }
            if (*end == 0 && val[0] >= '1' && val[0] <= '9' && v >= 1 && v <= 7) {
                gi->nvn_discard_pool = (uint32_t)v;
            } else if (!gi->nvn_discard_bad_line) {
                gi->nvn_discard_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_barrier_l2") == 0) {
            static const char *const k_l2[] = {"off", "on", "alternate"};
            int i2 = lookup(val, k_l2, 3);
            if (i2 >= 0) {
                gi->barrier_l2 = (uint32_t)i2;
            } else if (!gi->barrier_l2_bad_line) {
                gi->barrier_l2_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_barrier_elide") == 0) {
            static const char *const k_be[] = {"off", "on", "alternate"};
            int i2 = lookup(val, k_be, 3);
            if (i2 >= 0) {
                gi->barrier_elide = (uint32_t)i2;
            } else if (!gi->barrier_elide_bad_line) {
                gi->barrier_elide_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_barrier_merge") == 0) {
            static const char *const k_bm[] = {"off", "on", "alternate"};
            int i2 = lookup(val, k_bm, 3);
            if (i2 >= 0) {
                gi->barrier_merge = (uint32_t)i2;
            } else if (!gi->barrier_merge_bad_line) {
                gi->barrier_merge_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_compute_inval") == 0) {
            static const char *const k_ci[] = {"on", "off", "alternate"};
            int i2 = lookup(val, k_ci, 3);
            if (i2 >= 0) {
                gi->compute_inval = (uint32_t)i2;
            } else if (!gi->compute_inval_bad_line) {
                gi->compute_inval_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_bind_cache") == 0) {
            static const char *const k_bc[] = {"off", "on", "alternate"};
            int i2 = lookup(val, k_bc, 3);
            if (i2 >= 0) {
                gi->bind_cache = (uint32_t)i2;
            } else if (!gi->bind_cache_bad_line) {
                gi->bind_cache_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_gs_fold") == 0) {
            static const char *const k_gf[] = {"off", "on", "alternate"};
            int i2 = lookup(val, k_gf, 3);
            if (i2 >= 0) {
                gi->gs_fold = (uint32_t)i2;
            } else if (!gi->gs_fold_bad_line) {
                gi->gs_fold_bad_line = lineno;
            }
        } else if (strcmp(key, "lock_spin") == 0) {
            static const char *const k_ls[] = {"off", "on", "alternate"};
            int i2 = lookup(val, k_ls, 3);
            if (i2 >= 0) {
                gi->lock_spin = (uint32_t)i2;
            } else if (!gi->lock_spin_bad_line) {
                gi->lock_spin_bad_line = lineno;
            }
        } else if (strcmp(key, "nvn_command_ask") == 0) {
            static const char *const k_na[] = {"driver", "remember", "spill", "alternate"};
            int i2 = lookup(val, k_na, 4);
            if (i2 >= 0) {
                gi->nvn_command_ask = (uint32_t)i2;
            } else if (!gi->nvn_command_ask_bad_line) {
                gi->nvn_command_ask_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_swapchain_images") == 0) {
            static const char *const k_sci[] = {"game", "2", "3", "4", "5", "6"}; /* (sf163) 5, 6 */
            int i2 = lookup(val, k_sci, 6);
            if (i2 >= 0) {
                gi->swapchain_images = i2 ? (uint32_t)i2 + 1u : 0u;
            } else if (!gi->swapchain_images_bad_line) {
                gi->swapchain_images_bad_line = lineno;
            }
        } else if (strcmp(key, "present_pacing") == 0) {
            static const char *const k_pp[] = {"off", "on"};
            int i2 = lookup(val, k_pp, 2);
            if (i2 >= 0) {
                gi->present_pacing = i2 == 1;
            } else if (!gi->present_pacing_bad_line) {
                gi->present_pacing_bad_line = lineno;
            }
        } else if (strcmp(key, "nvn_command_min") == 0) {
            static const char *const k_nm[] = {"512", "1024", "2048", "4096", "8192", "16384"};
            int i2 = lookup(val, k_nm, 6);
            if (i2 >= 0) {
                gi->nvn_command_min = 512u << i2;
            } else if (!gi->nvn_command_min_bad_line) {
                gi->nvn_command_min_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_clear_skip") == 0) {
            static const char *const k_cs[] = {"on", "off", "alternate"};
            int i2 = lookup(val, k_cs, 3);
            if (i2 >= 0) {
                gi->clear_skip = (uint32_t)i2;
            } else if (!gi->clear_skip_bad_line) {
                gi->clear_skip_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_async_submit") == 0) {
            static const char *const k_as[] = {"on", "off"};
            int i2 = lookup(val, k_as, 2);
            if (i2 >= 0) {
                gi->async_submit_off = (uint32_t)i2;
            } else if (!gi->async_submit_bad_line) {
                gi->async_submit_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_sync_ahead") == 0) {
            static const char *const k_sa[] = {"off", "on", "alternate"};
            int i2 = lookup(val, k_sa, 3);
            if (i2 >= 0) {
                gi->sync_ahead = (uint32_t)i2;
            } else if (!gi->sync_ahead_bad_line) {
                gi->sync_ahead_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_render_condition") == 0) {
            static const char *const k_rc[] = {"on", "off", "alternate"};
            int i2 = lookup(val, k_rc, 3);
            if (i2 >= 0) {
                gi->render_cond = (uint32_t)i2;
            } else if (!gi->render_cond_bad_line) {
                gi->render_cond_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_tiled_cache") == 0) {
            static const char *const k_tc[] = {"off", "on", "alternate"};
            int i2 = lookup(val, k_tc, 3);
            if (i2 >= 0) {
                gi->tiled_cache = (uint32_t)i2;
            } else if (!gi->tiled_cache_bad_line) {
                gi->tiled_cache_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_mark_targets") == 0) {
            static const char *const k_mt[] = {"off", "on", "noblend"};
            int i2 = lookup(val, k_mt, 3);
            if (i2 >= 0) {
                gi->mark_targets = (uint32_t)i2;
            } else if (!gi->mark_targets_bad_line) {
                gi->mark_targets_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_zcull") == 0) {
            static const char *const k_zc[] = {"on", "off"};
            int i2 = lookup(val, k_zc, 2);
            if (i2 >= 0) {
                gi->zcull = (uint32_t)i2;
            } else if (!gi->zcull_bad_line) {
                gi->zcull_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_compression") == 0) {
            static const char *const k_gc[] = {"off", "on"};
            int i2 = lookup(val, k_gc, 2);
            if (i2 >= 0) {
                gi->compression = (uint32_t)i2;
            } else if (!gi->compression_bad_line) {
                gi->compression_bad_line = lineno;
            }
        } else if (strcmp(key, "clock_line") == 0) {
            static const char *const k_cl[] = {"off", "on"};
            int i2 = lookup(val, k_cl, 2);
            if (i2 >= 0) {
                gi->clock_line = (uint32_t)i2;
            } else if (!gi->clock_line_bad_line) {
                gi->clock_line_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_cached_pools") == 0) {
            static const char *const k_cp[] = {"uncached", "cached"};
            int i2 = lookup(val, k_cp, 2);
            if (i2 >= 0) {
                gi->cached_pools = (uint32_t)i2;
            } else if (!gi->cached_pools_bad_line) {
                gi->cached_pools_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_ordered_dither") == 0) {
            static const char *const k_di[] = {"keep", "flat"};
            int i2 = lookup(val, k_di, 2);
            if (i2 >= 0) {
                gi->dither = (uint32_t)i2;
            } else if (!gi->dither_bad_line) {
                gi->dither_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_timestamps") == 0) {
            static const char *const k_ts[] = {"ns", "raw"};
            int i2 = lookup(val, k_ts, 2);
            if (i2 >= 0) {
                gi->timestamps = (uint32_t)i2;
            } else if (!gi->timestamps_bad_line) {
                gi->timestamps_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_bisect") == 0) {
            if (!o2n_bisect_add_keys(val, gi->bisect, &gi->bisect_n, O2N_BISECT_MAX) &&
                !gi->bisect_bad_line) {
                gi->bisect_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_bisect_ms") == 0) {
            char *end = NULL;
            unsigned long v = strtoul(val, &end, 10);
            if (end && end != val && !*end && v >= 100 && v <= 60000) {
                gi->bisect_ms = (uint32_t)v;
            } else if (!gi->bisect_bad_line) {
                gi->bisect_bad_line = lineno;
            }
        } else if (strcmp(key, "texture_size") == 0) {
            uint32_t ts = 0;
            if (parse_texture_size(val, &ts)) {
                gi->texture_size = ts;
            } else if (!gi->texture_size_bad_line) {
                gi->texture_size_bad_line = lineno;
            }
        } else if (strcmp(key, "render") == 0) {
            uint16_t w = 0, h = 0;
            if (parse_wxh(val, &w, &h)) {
                gi->render_w = w;
                gi->render_h = h;
            } else if (!gi->render_bad_line) {
                gi->render_bad_line = lineno;
            }
        } else if (strcmp(key, "dynamic_floor") == 0) {
            uint16_t w = 0, h = 0;
            if (parse_wxh(val, &w, &h)) {
                gi->floor_w = w;
                gi->floor_h = h;
            } else if (!gi->floor_bad_line) {
                gi->floor_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_lod_bias_aniso") == 0) {
            /* A decimal with at most two places, -4.00 .. 4.00. */
            char *p = val;
            bool neg = *p == '-';
            p += neg || *p == '+';
            int32_t whole = 0, frac = 0, nfrac = 0;
            bool digits = false;
            while (*p >= '0' && *p <= '9' && whole < 100) {
                whole = whole * 10 + (*p++ - '0');
                digits = true;
            }
            if (*p == '.') {
                p++;
                while (*p >= '0' && *p <= '9' && nfrac < 2) {
                    frac = frac * 10 + (*p++ - '0');
                    nfrac++;
                    digits = true;
                }
            }
            frac = nfrac == 1 ? frac * 10 : frac;
            int32_t v = whole * 100 + frac;
            if (digits && *trim(p) == 0 && v <= 400) {
                gi->lod_bias_aniso_x100 = neg ? -v : v;
            } else if (!gi->lod_bias_aniso_bad_line) {
                gi->lod_bias_aniso_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_sync_cb_fence") == 0) {
            static const char *const k_scf[] = {"off", "on", "alternate"};
            int i2 = lookup(val, k_scf, 3);
            if (i2 >= 0) {
                gi->sync_cb_fence = (uint32_t)i2;
            } else if (!gi->sync_cb_fence_bad_line) {
                gi->sync_cb_fence_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_ubo_snap") == 0) {
            static const char *const k_us[] = {"off", "check", "fix", "redirect"};
            int i2 = lookup(val, k_us, 4);
            if (i2 >= 0) {
                gi->ubo_snap = (uint32_t)i2;
            } else if (!gi->ubo_snap_bad_line) {
                gi->ubo_snap_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_vs_probe") == 0) {
            static const char *const k_vp[] = {"off", "on", "alternate", "split", "check"};
            int i2 = lookup(val, k_vp, 5);
            if (i2 >= 0) {
                gi->vs_probe = (uint32_t)i2;
            } else if (!gi->vs_probe_bad_line) {
                gi->vs_probe_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_fs_split") == 0) {
            static const char *const k_fs[] = {"off", "on", "alternate"};
            int i2 = lookup(val, k_fs, 3);
            if (i2 >= 0) {
                gi->fs_split = (uint32_t)i2;
            } else if (!gi->fs_split_bad_line) {
                gi->fs_split_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_vtg_test") == 0) {
            char *end;
            unsigned long v[2] = {0, 0};
            const char *at = val;
            int got = 0;
            while (got < 2 && *at >= '0' && *at <= '9') {
                v[got++] = strtoul(at, &end, 10);
                at = end;
                while (*at == ' ' || *at == '\t') {
                    at++;
                }
            }
            if (got == 2 && *at == 0 && v[0] <= 1000000 && v[1] <= 1000000 && (!v[1] || v[1] > v[0])) {
                gi->vtg_test[0] = (uint32_t)v[0];
                gi->vtg_test[1] = (uint32_t)v[1];
            } else if (!gi->vtg_test_bad_line) {
                gi->vtg_test_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_cuts") == 0) {
            static const char *const k_cuts[] = {"off", "velocity", "hulls", "both", "cycle"};
            int i2 = lookup(val, k_cuts, 5);
            if (i2 >= 0) {
                gi->cuts = (uint32_t)i2;
            } else if (!gi->cuts_bad_line) {
                gi->cuts_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_ilist") == 0) {
            static const char *const k_il[] = {"off", "a", "b", "cycle"};
            int i2 = lookup(val, k_il, 4);
            if (i2 >= 0) {
                gi->ilist = (uint32_t)i2;
            } else if (!gi->ilist_bad_line) {
                gi->ilist_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_overlap_census") == 0) {
            static const char *const k_ovc[] = {"off", "on"};
            int i2 = lookup(val, k_ovc, 2);
            if (i2 >= 0) {
                gi->overlap_census = (uint32_t)i2;
            } else if (!gi->overlap_census_bad_line) {
                gi->overlap_census_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_kind_cache") == 0) {
            static const char *const k_kc[] = {"on", "off"};
            int i2 = lookup(val, k_kc, 2);
            if (i2 >= 0) {
                gi->kind_cache_off = (uint32_t)i2;
            } else if (!gi->kind_cache_bad_line) {
                gi->kind_cache_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_texinit_post") == 0) {
            static const char *const k_tpo[] = {"off", "on", "alternate", "loaded", "check"};
            int i2 = lookup(val, k_tpo, 5);
            if (i2 >= 0) {
                gi->texinit_post = (uint32_t)i2;
            } else if (!gi->texinit_post_bad_line) {
                gi->texinit_post_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_rec_copy") == 0) {
            static const char *const k_rc[] = {"off", "on", "alternate"};
            int i2 = lookup(val, k_rc, 3);
            if (i2 >= 0) {
                gi->rec_copy = (uint32_t)i2;
            } else if (!gi->rec_copy_bad_line) {
                gi->rec_copy_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_present_direct") == 0) {
            static const char *const k_pd[] = {"off", "on", "alternate"};
            int i2 = lookup(val, k_pd, 3);
            if (i2 >= 0) {
                gi->present_direct = (uint32_t)i2;
            } else if (!gi->present_direct_bad_line) {
                gi->present_direct_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_draw_stats") == 0) {
            static const char *const k_ds[] = {"on", "off"};
            int i2 = lookup(val, k_ds, 2);
            if (i2 >= 0) {
                gi->draw_stats_off = (uint32_t)i2;
            } else if (!gi->draw_stats_bad_line) {
                gi->draw_stats_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_rec_mirror") == 0) {
            static const char *const k_rm[] = {"off", "on", "alternate"};
            int i2 = lookup(val, k_rm, 3);
            if (i2 >= 0) {
                gi->rec_mirror = (uint32_t)i2;
            } else if (!gi->rec_mirror_bad_line) {
                gi->rec_mirror_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_texinit_early") == 0) {
            static const char *const k_tie[] = {"off", "on", "alternate"};
            int i2 = lookup(val, k_tie, 3);
            if (i2 >= 0) {
                gi->texinit_early = (uint32_t)i2;
            } else if (!gi->texinit_early_bad_line) {
                gi->texinit_early_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_tlv_half") == 0) {
            static const char *const k_tlv[] = {"off", "on", "alternate", "loaded"};
            int i2 = lookup(val, k_tlv, 4);
            if (i2 >= 0) {
                gi->tlv_half = (uint32_t)i2;
            } else if (!gi->tlv_half_bad_line) {
                gi->tlv_half_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_ring_mib") == 0) {
            char *end = NULL;
            long v = strtol(val, &end, 10);
            if (end && end != val && *trim(end) == 0 && (v == 0 || (v >= 4 && v <= 16))) {
                gi->ring_mib = (uint32_t)v;
            } else if (!gi->ring_mib_bad_line) {
                gi->ring_mib_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_taau4") == 0) {
            static const char *const k_t4[] = {"off", "on", "v5"};
            int i2 = lookup(val, k_t4, 3);
            if (i2 >= 0) {
                gi->taau4 = (uint32_t)i2;
            } else if (!gi->taau4_bad_line) {
                gi->taau4_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_velocity_bias") == 0) {
            /* (sf94) a word, then optionally the constant and the slope factor */
            static const char *const k_vb[] = {"off", "on", "alternate"};
            char word[16] = {0};
            float vbc = 64.0f, vbs = 0.5f;
            const int got = sscanf(val, "%15s %f %f", word, &vbc, &vbs);
            const int i2 = got == 1 || got == 3 ? lookup(word, k_vb, 3) : -1;
            if (i2 >= 0 && vbc >= 0.0f && vbc <= 65536.0f && vbs >= 0.0f && vbs <= 64.0f) {
                gi->velocity_bias = (uint32_t)i2;
                gi->velocity_bias_by[0] = vbc;
                gi->velocity_bias_by[1] = vbs;
            } else if (!gi->velocity_bias_bad_line) {
                gi->velocity_bias_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_rawcap") == 0) {
            char *end = NULL;
            long v = strtol(val, &end, 10);
            long o = 0;
            bool okv = end && end != val && (v == 0 || (v >= 2 && v <= 32));
            if (okv && *trim(end)) {
                char *e2 = NULL;
                o = strtol(end, &e2, 10);
                okv = e2 && e2 != end && *trim(e2) == 0 && (o == 0 || o == 1);
            }
            if (okv) {
                gi->rawcap[0] = (uint32_t)v;
                gi->rawcap[1] = (uint32_t)o;
            } else if (!gi->rawcap_bad_line) {
                gi->rawcap_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_present_nearest") == 0) {
            static const char *const k_pn[] = {"off", "on", "alternate"};
            int i2 = lookup(val, k_pn, 3);
            if (i2 >= 0) {
                gi->present_nearest = (uint32_t)i2;
            } else if (!gi->present_nearest_bad_line) {
                gi->present_nearest_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_vs_set") == 0) {
            static const char *const k_vss[] = {"off", "on", "alternate"};
            int i2 = lookup(val, k_vss, 3);
            if (i2 >= 0) {
                gi->vs_set = (uint32_t)i2;
                gi->vs_set_given = true;
            } else if (!gi->vs_set_bad_line) {
                gi->vs_set_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_fs_set") == 0) {
            static const char *const k_fss[] = {"off", "a", "b", "cycle"};
            int i2 = lookup(val, k_fss, 4);
            if (i2 >= 0) {
                gi->fs_set = (uint32_t)i2;
            } else if (!gi->fs_set_bad_line) {
                gi->fs_set_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_equal_bias") == 0) {
            static const char *const k_eb[] = {"off", "on", "alternate"};
            int i2 = lookup(val, k_eb, 3);
            if (i2 >= 0) {
                gi->equal_bias = (uint32_t)i2;
            } else if (!gi->equal_bias_bad_line) {
                gi->equal_bias_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_split_idle") == 0) {
            static const char *const k_si[] = {"off", "on", "alternate", "only", "only_alternate"};
            int i2 = lookup(val, k_si, 5);
            if (i2 >= 0) {
                gi->split_idle = (uint32_t)i2;
            } else if (!gi->split_idle_bad_line) {
                gi->split_idle_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_slist") == 0) {
            static const char *const k_sl[] = {"off", "on", "alternate"};
            int i2 = lookup(val, k_sl, 3);
            if (i2 >= 0) {
                gi->slist = (uint32_t)i2;
            } else if (!gi->slist_bad_line) {
                gi->slist_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_fs_ubo") == 0) {
            static const char *const k_fsu[] = {"off", "on", "alternate"};
            int i2 = lookup(val, k_fsu, 3);
            if (i2 >= 0) {
                gi->fs_ubo = (uint32_t)i2;
            } else if (!gi->fs_ubo_bad_line) {
                gi->fs_ubo_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_burst") == 0) {
            char *end = NULL;
            long v = strtol(val, &end, 10);
            if (end && end != val && *trim(end) == 0 && (v == 0 || (v >= 2 && v <= 8))) {
                gi->burst = (uint32_t)v;
            } else if (!gi->burst_bad_line) {
                gi->burst_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_bench") == 0) {
            static const char *const k_gb[] = {"off", "fp16"};
            int i2 = lookup(val, k_gb, 2);
            if (i2 >= 0) {
                gi->gpu_bench = (uint32_t)i2;
            } else if (!gi->gpu_bench_bad_line) {
                gi->gpu_bench_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_cut_outlines") == 0) {
            static const char *const k_co[] = {"off", "on", "alternate", "velocity", "velocity_alternate"};
            int i2 = lookup(val, k_co, 5);
            /* (sf108) small, small_alternate: 5, 6, then an optional percentage */
            char *end = NULL;
            const size_t skip = strncmp(val, "small_alternate", 15) == 0 ? 15u : strncmp(val, "small", 5) == 0 ? 5u : 0u;
            const long pc = skip && val[skip] ? strtol(val + skip, &end, 10) : 35;
            if (i2 >= 0) {
                gi->cut_outlines = (uint32_t)i2;
            } else if (skip && (!end || (end != val + skip && *trim(end) == 0)) && pc >= 5 && pc <= 100) {
                gi->cut_outlines = skip == 5u ? 5u : 6u;
                gi->cut_outlines_small = (uint32_t)pc;
            } else if (!gi->cut_outlines_bad_line) {
                gi->cut_outlines_bad_line = lineno;
            }
        } else if (strcmp(key, "pacing") == 0) {
            /* (sf194) on main+0x3ba4de0 0xd503237f 0x7e03ff2 0x78d4530 */
            static const char *const k_pg[] = {"off", "on", "loaded"};
            char tok[5][48], place[100];
            const char *s = val;
            uint32_t n = 0;
            bool fits = true;
            memset(tok, 0, sizeof(tok));
            for (;;) {
                s += strspn(s, " \t");
                const size_t len = strcspn(s, " \t");
                if (!len) {
                    break;
                }
                if (n == 5 || len >= sizeof(tok[0])) {
                    fits = false;
                    break;
                }
                memcpy(tok[n++], s, len);
                s += len;
            }
            const int i2 = lookup(tok[0], k_pg, 3);
            O2nPatch at;
            uint64_t fixed = 0, step = 0;
            memset(&at, 0, sizeof(at));
            snprintf(place, sizeof(place), "%s %s", tok[1], tok[2]);
            const bool sound = fits && n == 5 && o2n_patch_parse_entry(place, &at) && parse_u64(tok[3], &fixed) && fixed &&
                               parse_u64(tok[4], &step) && step && !(step & 7u);
            if ((i2 > 0 && sound) || (i2 == 0 && n == 1)) {
                gi->pacing = (uint32_t)i2;
                gi->pacing_at = at;
                gi->pacing_fixed = fixed;
                gi->pacing_step = step;
            } else if (!gi->pacing_bad_line) {
                gi->pacing_bad_line = lineno;
            }
        } else if (strcmp(key, "pacing_ui") == 0) {
            /* (sf205) main+0x21aa598 0xd503237f */
            if (o2n_patch_parse_entry(val, &gi->pacing_ui_at)) {
                gi->pacing_ui = true;
            } else if (!gi->pacing_ui_bad_line) {
                gi->pacing_ui_bad_line = lineno;
            }
        } else if (strcmp(key, "nav_behind") == 0) {
            /* (sf252) main+0x45c1d8c 0xd503237f */
            if (o2n_patch_parse_entry(val, &gi->nav_behind_at)) {
                gi->nav_behind = true;
            } else if (!gi->nav_behind_bad_line) {
                gi->nav_behind_bad_line = lineno;
            }
        } else if (strcmp(key, "targets_floor") == 0) {
            /* (sf440) main+0x2e74180 0xd503237f */
            if (o2n_patch_parse_entry(val, &gi->targets_floor_at)) {
                gi->targets_floor = true;
            } else if (!gi->targets_floor_bad_line) {
                gi->targets_floor_bad_line = lineno;
            }
        } else if (strcmp(key, "objects") == 0) {
            /* (7.32) main+0x1fbdcd0 0xd503237f */
            if (o2n_patch_parse_entry(val, &gi->objects_at)) {
                gi->objects = true;
            } else if (!gi->objects_bad_line) {
                gi->objects_bad_line = lineno;
            }
        } else if (strcmp(key, "cheats") == 0) {
            /* (7.32) main+0x184ba50 0xd503237f */
            if (o2n_patch_parse_entry(val, &gi->cheats_at)) {
                gi->cheats = true;
            } else if (!gi->cheats_bad_line) {
                gi->cheats_bad_line = lineno;
            }
        } else if (strcmp(key, "keep_targets") == 0) {
            /* (sf271) main+0x2476900 0xd503237f */
            if (o2n_patch_parse_entry(val, &gi->keep_targets_at)) {
                gi->keep_targets = true;
            } else if (!gi->keep_targets_bad_line) {
                gi->keep_targets_bad_line = lineno;
            }
        } else if (strcmp(key, "camera_step") == 0) {
            /* (sf262, sf273) main+0x109dc6c 0xd503237f main+0x10dc070 0xd503237f main+0x1203dc4 0xd503237f */
            char tok[6][32], place[72];
            const char *s = val;
            int n = 0;
            bool sound = true;
            memset(tok, 0, sizeof(tok));
            for (;;) {
                s += strspn(s, " \t");
                const size_t len = strcspn(s, " \t");
                if (!len) {
                    break;
                }
                if (n == 6 || len >= sizeof(tok[0])) {
                    sound = false;
                    break;
                }
                memcpy(tok[n++], s, len);
                s += len;
            }
            sound = sound && (n == 2 || n == 4 || n == 6);
            for (int k = 0; 2 * k < n && sound; k++) {
                snprintf(place, sizeof(place), "%s %s", tok[2 * k], tok[1 + 2 * k]);
                sound = o2n_patch_parse_entry(place, &gi->camera_step_at[k]);
            }
            if (sound) {
                gi->camera_step = (uint32_t)n / 2u;
            } else if (!gi->camera_step_bad_line) {
                gi->camera_step_bad_line = lineno;
            }
        } else if (strcmp(key, "collect_calm") == 0) {
            /* (sf247) on main+0x40192b0 0xd503237f main+0x40191dc 0xd503237f 0x7d571e0 0x12ed228:now 0x4092bb8:soon */
            static const char *const k_gc[] = {"", "on", "loaded"};
            char tok[14][32], place[72];
            const char *s = val;
            int n = 0;
            bool sound = true;
            memset(tok, 0, sizeof(tok));
            for (;;) {
                s += strspn(s, " \t");
                const size_t len = strcspn(s, " \t");
                if (!len) {
                    break;
                }
                if (n == 14 || len >= sizeof(tok[0])) {
                    sound = false;
                    break;
                }
                memcpy(tok[n++], s, len);
                s += len;
            }
            const int i2 = n ? lookup(tok[0], k_gc, 3) : -1;
            O2nPatch at[2];
            uint64_t num[9];
            memset(at, 0, sizeof(at));
            memset(num, 0, sizeof(num));
            sound = sound && n >= 6 && i2 > 0;
            for (int k = 0; k < 2 && sound; k++) {
                snprintf(place, sizeof(place), "%s %s", tok[1 + 2 * k], tok[2 + 2 * k]);
                sound = o2n_patch_parse_entry(place, &at[k]);
            }
            for (int k = 5; k < n && sound; k++) {
                char *end = NULL;
                num[k - 5] = strtoull(tok[k], &end, 16);
                const uint64_t how = k == 5 ? 0u : end && strcmp(end, ":now") == 0 ? 1u : end && strcmp(end, ":soon") == 0 ? 2u : 4u;
                sound = strncmp(tok[k], "0x", 2) == 0 && end && (k > 5 || !*end) && how < 4u && num[k - 5] && num[k - 5] % 4u == 0u && num[k - 5] < 0x10000000ull;
                num[k - 5] += how;
            }
            if (sound) {
                gi->collect_calm = (uint32_t)i2;
                memcpy(gi->collect_calm_at, at, sizeof(at));
                gi->collect_calm_time = num[0];
                for (int k = 0; k < 8; k++) {
                    gi->collect_calm_callers[k] = (uint32_t)num[1 + k];
                }
            } else if (!gi->collect_calm_bad_line) {
                gi->collect_calm_bad_line = lineno;
            }
        } else if (strcmp(key, "previous_pose") == 0) {
            /* (sf223) on main+0x3f1c340 0xd503237f main+0x3b55e00 0xd503237f */
            static const char *const k_pp[] = {"off", "on", "loaded"};
            char tok[7][32], place[72];
            const char *s = val;
            int n = 0;
            bool fits = true;
            memset(tok, 0, sizeof(tok));
            for (;;) {
                s += strspn(s, " \t");
                const size_t len = strcspn(s, " \t");
                if (!len) {
                    break;
                }
                if (n == 7 || len >= sizeof(tok[0])) {
                    fits = false;
                    break;
                }
                memcpy(tok[n++], s, len);
                s += len;
            }
            const int i2 = lookup(tok[0], k_pp, 3);
            O2nPatch at[3];
            memset(at, 0, sizeof(at));
            bool sound = fits && (n == 5 || n == 7);
            for (int k = 0; k < (n - 1) / 2 && sound; k++) {
                snprintf(place, sizeof(place), "%s %s", tok[1 + 2 * k], tok[2 + 2 * k]);
                sound = o2n_patch_parse_entry(place, &at[k]);
            }
            if ((i2 > 0 && sound) || (i2 == 0 && n == 1)) {
                gi->previous_pose = (uint32_t)i2;
                memcpy(gi->previous_pose_at, at, sizeof(at));
                gi->previous_pose_n = n > 1 ? (uint32_t)(n - 1) / 2u : 0u;
            } else if (!gi->previous_pose_bad_line) {
                gi->previous_pose_bad_line = lineno;
            }
        } else if (strcmp(key, "tiled_data") == 0) {
            static const char *const k_td[] = {"init", "use"}; /* (sf192) */
            const int i2 = lookup(val, k_td, 2);
            if (i2 >= 0) {
                gi->tiled_data = (uint32_t)i2;
            } else if (!gi->tiled_data_bad_line) {
                gi->tiled_data_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_menu_blur") == 0) {
            static const char *const k_mb[] = {"off", "on", "loaded"}; /* (sf187) */
            const int i2 = lookup(val, k_mb, 3);
            if (i2 >= 0) {
                gi->menu_blur = (uint32_t)i2;
            } else if (!gi->menu_blur_bad_line) {
                gi->menu_blur_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_unseen") == 0) {
            static const char *const k_us[] = {"off", "on", "loaded"}; /* (sf265) */
            const int i2 = lookup(val, k_us, 3);
            if (i2 >= 0) {
                gi->unseen = (uint32_t)i2;
            } else if (!gi->unseen_bad_line) {
                gi->unseen_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_fig_even") == 0) {
            static const char *const k_fe[] = {"off", "on", "loaded"}; /* (sf363) */
            const int i2 = lookup(val, k_fe, 3);
            if (i2 >= 0) {
                gi->fig_even = (uint32_t)i2;
            } else if (!gi->fig_even_bad_line) {
                gi->fig_even_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_ui_even") == 0) {
            static const char *const k_ue[] = {"off", "on", "loaded"}; /* (sf279) */
            const int i2 = lookup(val, k_ue, 3);
            if (i2 >= 0) {
                gi->ui_even = (uint32_t)i2;
            } else if (!gi->ui_even_bad_line) {
                gi->ui_even_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_lamp_keep") == 0) {
            static const char *const k_lk[] = {"off", "on", "loaded", "check"};
            const int i2 = lookup(val, k_lk, 4);
            if (i2 >= 0) {
                gi->lamp_keep = (uint32_t)i2;
            } else if (!gi->lamp_keep_bad_line) {
                gi->lamp_keep_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_skin_cull") == 0) {
            static const char *const k_sc[] = {"off", "on", "loaded"}; /* (sf296) */
            const int i2 = lookup(val, k_sc, 3);
            if (i2 >= 0) {
                gi->skin_cull = (uint32_t)i2;
            } else if (!gi->skin_cull_bad_line) {
                gi->skin_cull_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_shader_warm") == 0) {
            const bool on = strcmp(val, "on") == 0; /* (sf323) */
            if (on || strcmp(val, "off") == 0 || strcmp(val, "blank") == 0) {
                gi->shader_warm = on;
                gi->shader_warm_blank = strcmp(val, "blank") == 0; /* (sf454) */
            } else if (!gi->shader_warm_bad_line) {
                gi->shader_warm_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_lean") == 0) {
            static const char *const k_ln[] = {"off", "on", "loaded"}; /* (sf327) */
            const int i2 = lookup(val, k_ln, 3);
            if (i2 >= 0) {
                gi->lean = (uint32_t)i2;
            } else if (!gi->lean_bad_line) {
                gi->lean_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_sun_late") == 0) {
            static const char *const k_sl[] = {"off", "on", "loaded"}; /* (sf320) */
            const int i2 = lookup(val, k_sl, 3);
            if (i2 >= 0) {
                gi->sun_late = (uint32_t)i2;
            } else if (!gi->sun_late_bad_line) {
                gi->sun_late_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_late_prepass") == 0) {
            static const char *const k_lp[] = {"off", "on", "loaded"}; /* (sf316) */
            const int i2 = lookup(val, k_lp, 3);
            if (i2 >= 0) {
                gi->late_prepass = (uint32_t)i2;
            } else if (!gi->late_prepass_bad_line) {
                gi->late_prepass_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_box_ask") == 0) {
            static const char *const k_ba[] = {"off", "on", "loaded"}; /* (sf315) */
            const int i2 = lookup(val, k_ba, 3);
            if (i2 >= 0) {
                gi->box_ask = (uint32_t)i2;
            } else if (!gi->box_ask_bad_line) {
                gi->box_ask_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_volumes") == 0) {
            static const char *const k_vn[] = {"off", "on", "loaded", "count"}; /* (sf312) */
            const int i2 = lookup(val, k_vn, 4);
            if (i2 >= 0) {
                gi->volumes = (uint32_t)i2;
            } else if (!gi->volumes_bad_line) {
                gi->volumes_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_sun_ask") == 0) {
            static const char *const k_sa[] = {"off", "on", "loaded", "count"}; /* (sf311) */
            const int i2 = lookup(val, k_sa, 4);
            if (i2 >= 0) {
                gi->sun_ask = (uint32_t)i2;
            } else if (!gi->sun_ask_bad_line) {
                gi->sun_ask_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_marks") == 0) {
            static const char *const k_mk[] = {"off", "on", "loaded", "count"}; /* (sf337) */
            const int i2 = lookup(val, k_mk, 4);
            if (i2 >= 0) {
                gi->marks = (uint32_t)i2;
            } else if (!gi->marks_bad_line) {
                gi->marks_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_portrait") == 0) {
            static const char *const k_pt[] = {"off", "on", "loaded"}; /* (sf349) */
            const int i2 = lookup(val, k_pt, 3);
            if (i2 >= 0) {
                gi->portrait = (uint32_t)i2;
            } else if (!gi->portrait_bad_line) {
                gi->portrait_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_lights") == 0) {
            static const char *const k_lt[] = {"off", "on", "loaded"}; /* (sf332) */
            const int i2 = lookup(val, k_lt, 3);
            if (i2 >= 0) {
                gi->lights = (uint32_t)i2;
            } else if (!gi->lights_bad_line) {
                gi->lights_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_menu_lean") == 0) {
            static const char *const k_ml[] = {"off", "on", "loaded"}; /* (sf528) */
            const int i2 = lookup(val, k_ml, 3);
            if (i2 >= 0) {
                gi->menu_lean = (uint32_t)i2;
            } else if (!gi->menu_lean_bad_line) {
                gi->menu_lean_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_lamp_join") == 0) {
            static const char *const k_lj[] = {"off", "on", "loaded"}; /* (gpu_lamp_join) */
            const int i2 = lookup(val, k_lj, 3);
            if (i2 >= 0) {
                gi->lamp_join = (uint32_t)i2;
            } else if (!gi->lamp_join_bad_line) {
                gi->lamp_join_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_fs_mat") == 0) {
            static const char *const k_fm[] = {"off", "on", "loaded"}; /* (sf307) */
            const int i2 = lookup(val, k_fm, 3);
            if (i2 >= 0) {
                gi->fs_mat = (uint32_t)i2;
            } else if (!gi->fs_mat_bad_line) {
                gi->fs_mat_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_own_compression") == 0) {
            static const char *const k_oc[] = {"off", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12", "13", "14", "15", "on"}; /* (sf294) */
            const int i2 = lookup(val, k_oc, 17);
            if (i2 >= 0) {
                gi->own_comp = i2 == 16 ? 15u : (uint32_t)i2;
            } else if (!gi->own_comp_bad_line) {
                gi->own_comp_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_own_lean") == 0) {
            static const char *const k_ow[] = {"off", "on", "loaded"}; /* (sf346) */
            const int i2 = lookup(val, k_ow, 3);
            if (i2 >= 0) {
                gi->own_lean = (uint32_t)i2;
            } else if (!gi->own_lean_bad_line) {
                gi->own_lean_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_plate") == 0) {
            static const char *const k_pl[] = {"off", "on", "loaded"}; /* (sf278) */
            const int i2 = lookup(val, k_pl, 3);
            if (i2 >= 0) {
                gi->plate = (uint32_t)i2;
            } else if (!gi->plate_bad_line) {
                gi->plate_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_box_blur") == 0) {
            static const char *const k_bb[] = {"off", "on", "loaded", "even"}; /* (sf171) */
            const int i2 = lookup(val, k_bb, 4);
            if (i2 >= 0) {
                gi->box_blur = (uint32_t)i2;
            } else if (!gi->box_blur_bad_line) {
                gi->box_blur_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_zcull_keep") == 0) {
            static const char *const k_zk[] = {"off", "loaded", "on"}; /* (sf180) */
            int i2 = lookup(val, k_zk, 3);
            if (i2 >= 0) {
                gi->zcull_keep = (uint32_t)i2;
            } else if (!gi->zcull_keep_bad_line) {
                gi->zcull_keep_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_early_z") == 0) {
            static const char *const k_ez[] = {"off", "on", "loaded"}; /* (sf172) */
            const int i2 = lookup(val, k_ez, 3);
            if (i2 >= 0) {
                gi->early_z = (uint32_t)i2;
            } else if (!gi->early_z_bad_line) {
                gi->early_z_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_lod") == 0) {
            static const char *const k_lod[] = {"off", "on", "loaded"}; /* (sf173) */
            const int i2 = lookup(val, k_lod, 3);
            if (i2 >= 0) {
                gi->lod = (uint32_t)i2;
            } else if (!gi->lod_bad_line) {
                gi->lod_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_inst_prefetch") == 0) {
            static const char *const k_ipf[] = {"off", "on"}; /* (sf173) */
            const int i2 = lookup(val, k_ipf, 2);
            if (i2 >= 0) {
                gi->inst_prefetch = (uint32_t)i2;
            } else if (!gi->inst_prefetch_bad_line) {
                gi->inst_prefetch_bad_line = lineno;
            }
        } else if (strcmp(key, "addon") == 0) { /* (sf364) */
            const char *ap = val;
            uint32_t n = 0, digits = 0, len = 0;
            for (; *ap >= '0' && *ap <= '9' && n < 65536u; ap++, digits++) {
                n = n * 10u + (uint32_t)(*ap - '0');
            }
            bool good = digits && n && n <= 65535u && (*ap == ' ' || *ap == '\t') && gi->addons_n < O2N_ARRAY_SIZE(gi->addons);
            while (*ap == ' ' || *ap == '\t') {
                ap++;
            }
            for (; good && ap[len]; len++) {
                const char ch = ap[len];
                good = len + 1u < sizeof(gi->addons[0].name) && ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-' || ch == '.');
            }
            for (uint32_t i3 = 0; good && i3 < gi->addons_n; i3++) {
                good = gi->addons[i3].no != n;
            }
            if (good && len) {
                O2nAddon *const ad = &gi->addons[gi->addons_n++];
                ad->no = (uint16_t)n;
                memcpy(ad->name, ap, len + 1u);
            } else if (!gi->addons_bad_line) {
                gi->addons_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_framegen") == 0) {
            static const char *const k_fg[] = {"off", "on", "loaded", "on ahead", "loaded ahead", "on late", "loaded late", "on drawn", "loaded drawn"}; /* (sf163, sf275, sf352, sf368) */
            int i2 = lookup(val, k_fg, 9);
            if (i2 >= 0) {
                gi->framegen_drawn = i2 >= 7;
                i2 = i2 >= 7 ? i2 - 2 : i2;
                gi->framegen = (uint32_t)(i2 < 3 ? i2 : i2 < 5 ? i2 - 2 : i2 - 4);
                gi->framegen_ahead = i2 >= 3;
                gi->framegen_late = i2 >= 5;
            } else if (!gi->framegen_bad_line) {
                gi->framegen_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_sun_cache") == 0) {
            /* (sf164) the mode, then the entry form of a patch line */
            static const char *const k_sc[] = {"off", "probe", "loaded", "on"}; /* (the last two sf165) */
            const char *sp = val;
            char word[8] = {0};
            while (*sp && *sp != ' ' && *sp != '\t' && (size_t)(sp - val) + 1 < sizeof(word)) {
                word[sp - val] = *sp;
                sp++;
            }
            while (*sp == ' ' || *sp == '\t') {
                sp++;
            }
            const int i2 = lookup(word, k_sc, 4);
            O2nPatch at;
            memset(&at, 0, sizeof(at));
            if (i2 >= 0 && (o2n_patch_parse_entry(sp, &at) || (i2 == 0 && !*sp))) {
                gi->sun_cache = (uint32_t)i2;
                gi->sun_cache_at = at;
            } else if (!gi->sun_cache_bad_line) {
                gi->sun_cache_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_sun_cull") == 0) {
            /* (sf167) the mode, the entry form of a patch line, the table's offset */
            static const char *const k_su[] = {"off", "loaded", "on"};
            char word[8] = {0}, place[80] = {0};
            const char *sp = val;
            while (*sp && *sp != ' ' && *sp != '\t' && (size_t)(sp - val) + 1 < sizeof(word)) {
                word[sp - val] = *sp;
                sp++;
            }
            while (*sp == ' ' || *sp == '\t') {
                sp++;
            }
            const int i2 = lookup(word, k_su, 3);
            const char *last = strrchr(sp, ' ');
            O2nPatch at;
            uint64_t table = 0;
            memset(&at, 0, sizeof(at));
            if (last && (size_t)(last - sp) < sizeof(place)) {
                memcpy(place, sp, (size_t)(last - sp));
            }
            const bool sound = place[0] && o2n_patch_parse_entry(place, &at) && parse_u64(last + 1, &table) && table && !(table & 7u);
            if (i2 >= 0 && (sound || (i2 == 0 && !*sp))) {
                gi->sun_cull = (uint32_t)i2;
                gi->sun_cull_at = at;
                gi->sun_cull_table = table;
            } else if (!gi->sun_cull_bad_line) {
                gi->sun_cull_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_taau3_defade") == 0) {
            static const char *const k_df[] = {"off", "on", "loaded", "auto", "exact"}; /* (sf121; auto sf122; exact sf214) */
            int i2 = lookup(val, k_df, 5);
            if (i2 >= 0) {
                gi->taau3_defade = (uint32_t)i2;
            } else if (!gi->taau3_defade_bad_line) {
                gi->taau3_defade_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_sun_gate") == 0) {
            static const char *const k_sg[] = {"off", "count", "on", "sparse"}; /* (sf124; sparse sf125) */
            int i2 = lookup(val, k_sg, 4);
            if (i2 >= 0) {
                gi->sun_gate = (uint32_t)i2;
            } else if (!gi->sun_gate_bad_line) {
                gi->sun_gate_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_sun_gate_px") == 0) {
            char *end = NULL;
            const long px = strtol(val, &end, 10); /* (sf124) */
            if (end && end != val && *trim(end) == 0 && px >= 0 && px <= 65536) {
                gi->sun_gate_px = (uint32_t)px;
            } else if (!gi->sun_gate_px_bad_line) {
                gi->sun_gate_px_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_sun_gate_steps") == 0) {
            /* (sf124) <threshold>[/<cascades>] ..., space or comma apart */
            uint32_t n = 0;
            bool ok = true;
            float rt[O2N_SUN_GATE_STEPS] = {0};
            int32_t casc[O2N_SUN_GATE_STEPS] = {0};
            const char *c = val;
            while (ok && *c) {
                while (*c == ' ' || *c == '\t' || *c == ',') {
                    c++;
                }
                if (!*c) {
                    break;
                }
                char *e = NULL;
                const float f = strtof(c, &e);
                ok = e && e != c && f > 0.0f && f <= 1.0f && n < O2N_SUN_GATE_STEPS;
                long k = -1;
                if (ok && *e == '/') {
                    const char *d = e + 1;
                    k = strtol(d, &e, 10);
                    ok = e && e != d && k >= 1 && k <= 4;
                }
                ok = ok && (*e == 0 || *e == ' ' || *e == '\t' || *e == ',');
                if (ok) {
                    rt[n] = f;
                    casc[n] = (int32_t)k;
                    n++;
                    c = e;
                }
            }
            if (ok && n) {
                gi->sun_gate_n = n;
                memcpy(gi->sun_gate_rt, rt, sizeof(rt));
                memcpy(gi->sun_gate_casc, casc, sizeof(casc));
            } else if (!gi->sun_gate_steps_bad_line) {
                gi->sun_gate_steps_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_cond_skip") == 0) {
            static const char *const k_cs[] = {"off", "on", "alternate", "count", /* (sf110) */
                                               "on prepass", "on prepass alternate", "on prepass count"}; /* (twins) */
            int i2 = lookup(val, k_cs, 7);
            if (i2 >= 0) {
                gi->cond_skip = i2 < 4 ? (uint32_t)i2 : 1u | (uint32_t)(i2 - 3) << 4;
            } else if (!gi->cond_skip_bad_line) {
                gi->cond_skip_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_shadow_copy") == 0) {
            static const char *const k_shc[] = {"off", "on", "check"};
            int i2 = lookup(val, k_shc, 3);
            if (i2 >= 0) {
                gi->shadow_copy = (uint32_t)i2;
            } else if (!gi->shadow_copy_bad_line) {
                gi->shadow_copy_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_shadow_census") == 0) {
            static const char *const k_sc[] = {"off", "on"};
            int i2 = lookup(val, k_sc, 2);
            if (i2 >= 0) {
                gi->shadow_census = (uint32_t)i2;
            } else if (!gi->shadow_census_bad_line) {
                gi->shadow_census_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_lut_keep") == 0) {
            static const char *const k_lk[] = {"off", "count", "on", "cycle"};
            int i2 = lookup(val, k_lk, 4);
            if (i2 >= 0) {
                gi->lut_keep = (uint32_t)i2;
            } else if (!gi->lut_keep_bad_line) {
                gi->lut_keep_bad_line = lineno;
            }
        } else if (strcmp(key, "cvar_alt") == 0) {
            if (gi->cvar_alt_count < O2N_CVAR_ALT_MAX && cvar_alt_parse(val, &gi->cvar_alt[gi->cvar_alt_count])) {
                gi->cvar_alt_count++;
            } else if (!gi->cvar_alt_bad_line) {
                gi->cvar_alt_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_taau3_lock") == 0) {
            static const char *const k_lock3[] = {"off", "on", "edge", "slim"};
            int i2 = lookup(val, k_lock3, 4);
            if (i2 >= 0) {
                gi->taau3_lock = (uint32_t)i2;
            } else if (!gi->taau3_lock_bad_line) {
                gi->taau3_lock_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_taau3_sharp") == 0) {
            int i2 = lookup(val, k_onoff, 2);
            if (i2 >= 0) {
                gi->taau3_sharp = (uint32_t)i2;
            } else if (!gi->taau3_sharp_bad_line) {
                gi->taau3_sharp_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_taau3_alias") == 0) {
            int i2 = lookup(val, k_onoff, 2);
            if (i2 >= 0) {
                gi->taau3_alias = (uint32_t)i2;
            } else if (!gi->taau3_alias_bad_line) {
                gi->taau3_alias_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_taau3") == 0) {
            static const char *const k_t3[] = {"off", "on", "alternate"};
            int i2 = lookup(val, k_t3, 3);
            if (i2 >= 0) {
                gi->taau3 = (uint32_t)i2;
            } else if (!gi->taau3_bad_line) {
                gi->taau3_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_taau") == 0) {
            static const char *const k_ta[] = {"off", "on", "alternate", "measure"};
            int i2 = lookup(val, k_ta, 4);
            if (i2 >= 0) {
                gi->taau = (uint32_t)i2;
            } else if (!gi->taau_bad_line) {
                gi->taau_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_alpha_scissor") == 0) {
            static const char *const k_as[] = {"off", "on", "alternate"};
            int i2 = lookup(val, k_as, 3);
            if (i2 >= 0) {
                gi->alpha_scissor = (uint32_t)i2;
            } else if (!gi->alpha_scissor_bad_line) {
                gi->alpha_scissor_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_dither_skip") == 0) {
            static const char *const k_ds[] = {"off", "on", "alternate"};
            int i2 = lookup(val, k_ds, 3);
            if (i2 >= 0) {
                gi->dither_skip = (uint32_t)i2;
            } else if (!gi->dither_skip_bad_line) {
                gi->dither_skip_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_point_fold") == 0) {
            static const char *const k_pf[] = {"off", "on", "alternate"};
            int i2 = lookup(val, k_pf, 3);
            if (i2 >= 0) {
                gi->point_fold = (uint32_t)i2;
            } else if (!gi->point_fold_bad_line) {
                gi->point_fold_bad_line = lineno;
            }
        } else if (strcmp(key, "fps_adaptive_alt") == 0) {
            if (strcmp(val, "on") == 0 || strcmp(val, "off") == 0) {
                gi->fps_adaptive_alt = strcmp(val, "on") == 0;
            } else if (!gi->fps_adaptive_alt_bad_line) {
                gi->fps_adaptive_alt_bad_line = lineno;
            }
        } else if (strcmp(key, "fps_adaptive") == 0) {
            char *end = NULL;
            long v = strtol(val, &end, 10);
            if (end && end != val && *trim(end) == 0 && (v == 0 || (v >= 10 && v <= 60))) {
                gi->fps_adaptive = (uint32_t)v;
            } else if (!gi->fps_adaptive_bad_line) {
                gi->fps_adaptive_bad_line = lineno;
            }
        } else if (strcmp(key, "fps_adaptive_down") == 0) {
            /* (sf95) milliseconds, e.g. 38.5 */
            char *end = NULL;
            const float v = strtof(val, &end);
            if (end && end != val && *trim(end) == 0 && (v == 0.0f || (v >= 33.4f && v <= 60.0f))) {
                gi->fps_adaptive_down_us = (uint32_t)(v * 1000.0f + 0.5f);
            } else if (!gi->fps_adaptive_down_bad_line) {
                gi->fps_adaptive_down_bad_line = lineno;
            }
        } else if (strcmp(key, "port_menu") == 0) {
            if (strcmp(val, "on") == 0 || strcmp(val, "off") == 0) {
                gi->port_menu = val[1] == 'n';
            } else if (!gi->port_menu_bad_line) {
                gi->port_menu_bad_line = lineno;
            }
        } else if (strcmp(key, "screen_meter") == 0) {
            if (strcmp(val, "on") == 0 || strcmp(val, "off") == 0) {
                gi->screen_meter = val[1] == 'n';
            } else if (!gi->screen_meter_bad_line) {
                gi->screen_meter_bad_line = lineno;
            }
        } else if (strcmp(key, "engine_slack") == 0) {
            /* (sf105) 0x89230f8 10 33.34 [alternate] */
            char *e1 = NULL, *e2 = NULL, *e3 = NULL;
            const unsigned long long at = strtoull(val, &e1, 16);
            const float lo = e1 && e1 != val ? strtof(e1, &e2) : 0.0f;
            const float hi = e2 && e2 != e1 ? strtof(e2, &e3) : 0.0f;
            const char *rest = e3 && e3 != e2 ? trim(e3) : "?";
            const bool alt = strcmp(rest, "alternate") == 0;
            if (at >= 0x1000ull && at < (1ull << 32) && !(at & 7) && lo >= 0.0f && hi > lo && hi <= 60.0f &&
                (alt || *rest == 0)) {
                gi->engine_slack_at = (uint64_t)at;
                gi->engine_slack_us[0] = (uint32_t)(lo * 1000.0f + 0.5f);
                gi->engine_slack_us[1] = (uint32_t)(hi * 1000.0f + 0.5f);
                gi->engine_slack_alt = alt;
            } else if (!gi->engine_slack_bad_line) {
                gi->engine_slack_bad_line = lineno;
            }
        } else if (strcmp(key, "texture_boost") == 0) {
            /* (sf527) 0x8a71568 400 */
            char *end = NULL, *end2 = NULL;
            const unsigned long long at = strtoull(val, &end, 16);
            const unsigned long pct = end && end != val ? strtoul(end, &end2, 10) : 0;
            if (end2 && end2 != end && !end2[strspn(end2, " \t")] && at >= 0x1000ull && at < (1ull << 32) && !(at & 7u) && pct >= 100 && pct <= 1600) {
                gi->texture_boost_at = at;
                gi->texture_boost_pct = (uint32_t)pct;
            } else if (!gi->texture_boost_bad_line) {
                gi->texture_boost_bad_line = lineno;
            }
        } else if (strcmp(key, "fast_unlock") == 0 || strcmp(key, "fast_unpack") == 0) {
            const uint32_t k = key[7] == 'p'; /* the second is unpack */
            gi->unpack[k] = o2n_patch_parse_entry(val, &gi->unpack_at[k]);
            if (!gi->unpack[k] && !gi->unpack_bad_line) {
                gi->unpack_bad_line = lineno;
            }
        } else if (strcmp(key, "shader_stubs") == 0) {
            /* (7.32) main+0x24afc34 0xd503237f 0x1d0cb70 0x1d0cc28 */
            char *end = NULL, *end2 = NULL;
            const bool at = o2n_patch_parse_entry(val, &gi->stubs_at);
            const unsigned long long get = at ? strtoull(gi->stubs_at.note, &end, 16) : 0, give = end && end != gi->stubs_at.note ? strtoull(end, &end2, 16) : 0;
            if (end2 && end2 != end && get >= 0x1000ull && get < (1ull << 32) && !(get & 3u) && give >= 0x1000ull && give < (1ull << 32) && !(give & 3u)) {
                gi->stubs_memory[0] = (uint32_t)get;
                gi->stubs_memory[1] = (uint32_t)give;
                gi->stubs = true;
            } else if (!gi->stubs_bad_line) {
                gi->stubs_bad_line = lineno;
            }
        } else if (strcmp(key, "fast_loads") == 0) {
            /* (sf540) 0x1ca2424 0x7d56c08 */
            char *end = NULL, *end2 = NULL;
            const unsigned long long fn = strtoull(val, &end, 16);
            const unsigned long long lim = end && end != val ? strtoull(end, &end2, 16) : 0;
            if (end2 && end2 != end && !end2[strspn(end2, " \t")] && fn >= 0x1000ull && fn < (1ull << 32) && !(fn & 3u) && lim >= 0x1000ull && lim < (1ull << 32) && !(lim & 3u)) {
                gi->fast_loads_at[0] = fn;
                gi->fast_loads_at[1] = lim;
            } else if (!gi->fast_loads_bad_line) {
                gi->fast_loads_bad_line = lineno;
            }
        } else if (strcmp(key, "texture_pool") == 0) {
            /* (sf180) 0x8a715e0 0x7e479c0 0x7d2d388 760 2000 160 */
            const char *s = val;
            unsigned long long v[6] = {0};
            uint32_t n = 0;
            while (n < 6) {
                char *end = NULL;
                v[n] = strtoull(s, &end, n < 3 ? 16 : 10);
                if (!end || end == s) {
                    break;
                }
                s = end;
                n++;
            }
            bool ok = n == 6 && !s[strspn(s, " \t")] && v[3] >= 64 && v[3] <= v[4] && v[4] <= 4096 && v[5] <= 1024;
            for (uint32_t k = 0; k < 3; k++) {
                ok = ok && v[k] >= 0x1000ull && v[k] < (1ull << 32) && !(v[k] & 7u);
            }
            if (ok) {
                for (uint32_t k = 0; k < 3; k++) {
                    gi->texture_pool_at[k] = v[k];
                    gi->texture_pool_mb[k] = (uint32_t)v[3 + k];
                }
            } else if (!gi->texture_pool_bad_line) {
                gi->texture_pool_bad_line = lineno;
            }
        } else if (strcmp(key, "anim_fast") == 0) {
            static const char *const k_an[] = {"off", "loaded", "on"}; /* (sf182) */
            const int i2 = lookup(val, k_an, 3);
            if (i2 >= 0) {
                gi->anim_fast = (uint32_t)i2;
            } else if (!gi->anim_fast_bad_line) {
                gi->anim_fast_bad_line = lineno;
            }
        } else if (strcmp(key, "anim_work") == 0) {
            static const char *const k_aw[] = {"off", "loaded", "on"}; /* (sf328) */
            const int i2 = lookup(val, k_aw, 3);
            if (i2 >= 0) {
                gi->anim_work = (uint32_t)i2;
            } else if (!gi->anim_work_bad_line) {
                gi->anim_work_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_cut") == 0) {
            static const char *const k_gc[] = {"off", "any", "early"}; /* (sf442) g_o2n_cut_on's numbers */
            const int i2 = lookup(val, k_gc, 3);
            if (i2 >= 0) {
                gi->gpu_cut = (uint32_t)i2;
            } else if (!gi->gpu_cut_bad_line) {
                gi->gpu_cut_bad_line = lineno;
            }
        } else if (strcmp(key, "rhi_keep") == 0) {
            static const char *const k_rk[] = {"off", "loaded", "on"}; /* (sf335) */
            const int i2 = lookup(val, k_rk, 3);
            if (i2 >= 0) {
                gi->rhi_keep = (uint32_t)i2;
            } else if (!gi->rhi_keep_bad_line) {
                gi->rhi_keep_bad_line = lineno;
            }
        } else if (strcmp(key, "menu_hold") == 0) {
            static const char *const k_mh[] = {"off", "on", "loaded"}; /* (sf528) */
            const int i2 = lookup(val, k_mh, 3);
            if (i2 >= 0) {
                gi->menu_hold = (uint32_t)i2;
            } else if (!gi->menu_hold_bad_line) {
                gi->menu_hold_bad_line = lineno;
            }
        } else if (strcmp(key, "rt_chain") == 0) {
            static const char *const k_rt[] = {"off", "loaded", "on"}; /* (sf331) */
            const int i2 = lookup(val, k_rt, 3);
            if (i2 >= 0) {
                gi->rt_chain = (uint32_t)i2;
            } else if (!gi->rt_chain_bad_line) {
                gi->rt_chain_bad_line = lineno;
            }
        } else if (strcmp(key, "res_rule") == 0) {
            static const char *const k_rr[] = {"off", "on", "loaded"}; /* (sf361) */
            const int i2 = lookup(val, k_rr, 3);
            if (i2 >= 0) {
                gi->res_rule = (uint32_t)i2;
            } else if (!gi->res_rule_bad_line) {
                gi->res_rule_bad_line = lineno;
            }
        } else if (strcmp(key, "game_fast") == 0) {
            static const char *const k_gf[] = {"off", "loaded", "on"}; /* (sf328) */
            const int i2 = lookup(val, k_gf, 3);
            if (i2 >= 0) {
                gi->game_fast = (uint32_t)i2;
            } else if (!gi->game_fast_bad_line) {
                gi->game_fast_bad_line = lineno;
            }
        } else if (strcmp(key, "bind_fast") == 0) {
            static const char *const k_bf[] = {"off", "loaded", "on"}; /* (sf184) */
            const int i2 = lookup(val, k_bf, 3);
            if (i2 >= 0) {
                gi->bind_fast = (uint32_t)i2;
            } else if (!gi->bind_fast_bad_line) {
                gi->bind_fast_bad_line = lineno;
            }
        } else if (strcmp(key, "heap_blocks") == 0) { /* (sf258) */
            char *end = NULL;
            const unsigned long mb = strcmp(val, "off") == 0 ? 0ul : strtoul(val, &end, 10);
            if (!end || (end != val && *end == 0 && mb >= 32ul && mb <= 1024ul)) {
                gi->heap_blocks = (uint32_t)mb;
            } else if (!gi->heap_blocks_bad_line) {
                gi->heap_blocks_bad_line = lineno;
            }
        } else if (strcmp(key, "code_blocks") == 0) {
            if (strcmp(val, "on") == 0 || strcmp(val, "off") == 0) { /* (sf258) */
                gi->code_small = val[1] == 'f';
            } else if (!gi->code_blocks_bad_line) {
                gi->code_blocks_bad_line = lineno;
            }
        } else if (strcmp(key, "hook_spare") == 0) {
            /* (sf183) main+0x47af50 0x00000000 44 */
            char place[100];
            O2nPatch at;
            char *end = NULL;
            const char *last = strrchr(val, ' ');
            const size_t len = last ? (size_t)(last - val) : 0;
            const unsigned long words = last ? strtoul(last + 1, &end, 10) : 0;
            memset(&at, 0, sizeof(at));
            if (len && len < sizeof(place) && end != last + 1 && !*end && words >= 6 && words <= 1024) {
                memcpy(place, val, len);
                place[len] = 0;
                if (o2n_patch_parse_entry(place, &at) && !(at.offset & 7u) && at.old_word == 0) {
                    gi->hook_spare_at = at;
                    gi->hook_spare_words = (uint32_t)words;
                }
            }
            if (!gi->hook_spare_words && !gi->hook_spare_bad_line) {
                gi->hook_spare_bad_line = lineno;
            }
        } else if (strcmp(key, "page_cache") == 0) {
            /* (sf181) on main+0x1cb53a0 0xf9401008 0x1cb56c0 96 */
            static const char *const k_pc[] = {"off", "on"};
            char tok[5][48], place[100];
            const char *s = val;
            uint32_t n = 0;
            bool fits = true;
            memset(tok, 0, sizeof(tok));
            for (;;) {
                s += strspn(s, " \t");
                const size_t len = strcspn(s, " \t");
                if (!len) {
                    break;
                }
                if (n == 5 || len >= sizeof(tok[0])) {
                    fits = false;
                    break;
                }
                memcpy(tok[n++], s, len);
                s += len;
            }
            const int i2 = lookup(tok[0], k_pc, 2);
            O2nPatch at;
            uint64_t evict = 0;
            char *end = NULL;
            const unsigned long mb = strtoul(tok[4], &end, 10);
            memset(&at, 0, sizeof(at));
            snprintf(place, sizeof(place), "%s %s", tok[1], tok[2]);
            const bool sound = fits && n == 5 && o2n_patch_parse_entry(place, &at) && parse_u64(tok[3], &evict) && evict &&
                               !(evict & 3u) && end != tok[4] && !*end && mb >= 16 && mb <= 512;
            if ((i2 == 1 && sound) || (i2 == 0 && n == 1)) {
                gi->page_cache = (uint32_t)i2;
                gi->page_cache_at = at;
                gi->page_cache_evict = evict;
                gi->page_cache_keep = (uint32_t)mb;
            } else if (!gi->page_cache_bad_line) {
                gi->page_cache_bad_line = lineno;
            }
        } else if (strcmp(key, "engine_sync") == 0) {
            /* (sf129) 0x84b1ce0 */
            char *e1 = NULL;
            const unsigned long long at = strtoull(val, &e1, 16);
            const char *rest = e1 && e1 != val ? trim(e1) : "?";
            if (at >= 0x1000ull && at < (1ull << 32) && !(at & 7) && *rest == 0) {
                gi->engine_sync_at = (uint64_t)at;
            } else if (!gi->engine_sync_bad_line) {
                gi->engine_sync_bad_line = lineno;
            }
        } else if (strcmp(key, "fps_adaptive_up") == 0) {
            char *end = NULL;
            long v = strtol(val, &end, 10);
            long fr = 0; /* (sf86) an optional second number: the good frames the way up needs */
            bool okv = end && end != val && (v == 0 || (v >= 50 && v <= 100));
            if (okv && *trim(end)) {
                char *e2 = NULL;
                fr = strtol(end, &e2, 10);
                okv = e2 && e2 != end && *trim(e2) == 0 && fr >= 16 && fr <= 256;
            }
            if (okv) {
                gi->fps_adaptive_up = (uint32_t)v;
                gi->fps_adaptive_up_frames = (uint32_t)fr;
            } else if (!gi->fps_adaptive_up_bad_line) {
                gi->fps_adaptive_up_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_quad_clear") == 0) {
            if (strcmp(val, "off") == 0) {
                gi->quad_clear = 0;
            } else if (strcmp(val, "on") == 0) {
                gi->quad_clear = 1;
            } else if (strcmp(val, "alternate") == 0) {
                gi->quad_clear = 2;
            } else if (!gi->quad_clear_bad_line) {
                gi->quad_clear_bad_line = lineno;
            }
        } else if (strcmp(key, "service_core3_priority") == 0) {
            char *end = NULL;
            long v = strtol(val, &end, 10);
            if (end && end != val && *trim(end) == 0 && v >= 24 && v <= 59) {
                gi->service_core3_priority = (uint32_t)v;
            } else if (!gi->service_core3_priority_bad_line) {
                gi->service_core3_priority_bad_line = lineno;
            }
        } else if (strcmp(key, "service_core3") == 0) {
            /* Stored plus one: 0 is the default (on). */
            if (strcmp(val, "off") == 0) {
                gi->service_core3 = O2N_SVC_CORE3_OFF + 1;
            } else if (strcmp(val, "on") == 0) {
                gi->service_core3 = O2N_SVC_CORE3_ON + 1;
            } else if (strcmp(val, "alternate") == 0) {
                gi->service_core3 = O2N_SVC_CORE3_ALTERNATE + 1;
            } else if (!gi->service_core3_bad_line) {
                gi->service_core3_bad_line = lineno;
            }
        } else if (strcmp(key, "game_core3") == 0) {
            char *end = NULL;
            const long wp = strncmp(val, "workers", 7) == 0 ? (val[7] ? strtol(val + 7, &end, 10) : 41) : 0;
            if (strcmp(val, "on") == 0 || strcmp(val, "off") == 0) {
                gi->game_core3 = strcmp(val, "on") == 0;
            } else if (wp >= 1 && wp <= 63 && (!end || (end != val + 7 && *trim(end) == 0))) {
                gi->game_core3 = true; /* (sf112) workers */
                gi->game_core3_min_prio = (int32_t)wp;
            } else if (!gi->game_core3_bad_line) {
                gi->game_core3_bad_line = lineno;
            }
        } else if (strcmp(key, "gpu_max_anisotropy") == 0) {
            /* [@<option>] 1|2|4|8|16: with an option, only while it is on. */
            static const char *const k_aniso[] = {"1", "2", "4", "8", "16"};
            uint32_t k = 0;
            bool ref_ok = true;
            if (*val == '@') {
                size_t n = word_len(val + 1);
                k = option_ref(gi, val + 1, n);
                ref_ok = k != 0;
                val = trim(val + 1 + n);
            }
            int i2 = ref_ok ? lookup(val, k_aniso, 5) : -1;
            if (i2 >= 0 && k) {
                gi->max_aniso_opt[k - 1] = (uint8_t)(1u << i2);
            } else if (i2 >= 0) {
                gi->max_aniso = 1u << i2;
            } else if (!gi->max_aniso_bad_line) {
                gi->max_aniso_bad_line = lineno;
            }
        } else if (strcmp(key, "note") == 0) {
            /* note = <option> <text>, once per option declared above. */
            size_t n = word_len(val);
            uint32_t k = option_ref(gi, val, n);
            const char *text = trim(val + n);
            if (k && *text && strlen(text) < O2N_OPTION_NOTE_MAX && !gi->option[k - 1].note[0]) {
                o2n_strlcpy(gi->option[k - 1].note, text, O2N_OPTION_NOTE_MAX);
            } else if (!gi->option_bad_line) {
                gi->option_bad_line = lineno;
            }
        } else if (strcmp(key, "upscale") == 0) {
            /* upscale = <group> [<value>], once: a group with a member
               declared above, and "<group>:<value>" declared above. */
            size_t n = word_len(val);
            bool known = false;
            for (uint32_t k = 0; k < gi->option_count; k++) {
                size_t g = o2n_option_group_len(gi->option[k].name);
                known |= g && g == n && strncmp(gi->option[k].name, val, n) == 0;
            }
            const char *pv = val + n;
            while (*pv == ' ' || *pv == '\t') {
                pv++;
            }
            size_t m = word_len(pv);
            char plain[O2N_OPTION_NAME_MAX] = "";
            bool plain_ok = true;
            if (m) {
                plain_ok = n + 1 + m < O2N_OPTION_NAME_MAX && !pv[m];
                if (plain_ok) {
                    o2n_snprintf(plain, sizeof(plain), "%.*s:%.*s", (int)n, val, (int)m, pv);
                    plain_ok = option_ref(gi, plain, strlen(plain)) != 0;
                }
            }
            if (known && (m ? plain_ok : !val[n]) && !gi->upscale_group[0]) {
                memcpy(gi->upscale_group, val, n);
                gi->upscale_group[n] = 0;
                memcpy(gi->upscale_plain, plain, sizeof(plain));
            } else if (!gi->option_bad_line) {
                gi->option_bad_line = lineno;
            }
        } else if (strcmp(key, "scene_upscale") == 0) {
            /* scene_upscale = on, once. */
            if (strcmp(val, "on") == 0 && !gi->scene_upscale) {
                gi->scene_upscale = true;
            } else if (!gi->option_bad_line) {
                gi->option_bad_line = lineno;
            }
        } else if (strcmp(key, "scene_fxaa") == 0) {
            /* scene_fxaa = [@<option>] on, once. */
            uint32_t k = 0;
            bool ref_ok = true;
            if (*val == '@') {
                size_t n = word_len(val + 1);
                k = option_ref(gi, val + 1, n);
                ref_ok = k != 0;
                val = trim(val + 1 + n);
            }
            if (ref_ok && strcmp(val, "on") == 0 && !gi->scene_fxaa) {
                gi->scene_fxaa = true;
                gi->scene_fxaa_opt = k;
            } else if (!gi->scene_fxaa_bad_line) {
                gi->scene_fxaa_bad_line = lineno;
            }
        } else if (strcmp(key, "shader_swap") == 0) {
            if (gi->shader_swap_count < O2N_SHADER_SWAP_MAX &&
                parse_shader_swap(gi, val, &gi->shader_swap[gi->shader_swap_count])) {
                gi->shader_swap_count++;
            } else if (!gi->shader_swap_bad_line) {
                gi->shader_swap_bad_line = lineno;
            }
        } else if (strcmp(key, "shader_depth_off") == 0) {
            if (gi->shader_depth_off_count < O2N_SHADER_DEPTH_OFF_MAX &&
                parse_shader_depth_off(gi, val,
                                       &gi->shader_depth_off[gi->shader_depth_off_count])) {
                gi->shader_depth_off_count++;
            } else if (!gi->shader_depth_off_bad_line) {
                gi->shader_depth_off_bad_line = lineno;
            }
        } else if (strcmp(key, "stall_dump") == 0) {
            if (gi->stall_dump_count < O2N_PEEK_MAX &&
                o2n_peek_parse(val, &gi->stall_dump[gi->stall_dump_count])) {
                gi->stall_dump_count++;
            } else if (!gi->stall_dump_bad_line) {
                gi->stall_dump_bad_line = lineno;
            }
        }
    }
    fclose(f);
    if (gi->present_gate_keep_n && !gi->has_present_gate && !gi->present_gate_keep_bad_line) {
        gi->present_gate_keep_bad_line = keep_line; /* keys for a gate that is not there */
    }
    return gi->title_id != 0;
}

bool o2n_option_on(const O2nGameInfo *gi, const O2nConfig *cfg, uint32_t k, bool *chosen)
{
    if (chosen) {
        *chosen = false;
    }
    if (k >= gi->option_count) {
        return false;
    }
    const char *name = gi->option[k].name;
    size_t ug = strlen(gi->upscale_group);
    if (ug && o2n_option_group_len(name) == ug && strncmp(name, gi->upscale_group, ug) == 0) {
        /* The upscale group follows the upscaling setting; with none, the
           plain member (or no member) is on. */
        if (chosen) {
            *chosen = cfg && cfg->upscaling[0];
        }
        int m = o2n_upscaling_member(gi, cfg);
        if (m < 0 && gi->upscale_plain[0]) {
            m = (int)option_ref(gi, gi->upscale_plain, strlen(gi->upscale_plain)) - 1;
        }
        return m == (int)k;
    }
    if (o2n_option_group_len(name)) {
        /* A group: the player's choice for any member decides the group (the
           first member chosen on, in game.ini order; none: the game's own
           code); without one, the member that is on by default. */
        bool decided = false;
        int on = -1;
        for (uint32_t m = 0; m < gi->option_count; m++) {
            if (m != k && !o2n_option_same_group(gi->option[m].name, name)) {
                continue;
            }
            for (uint32_t i = 0; cfg && i < cfg->option_count; i++) {
                if (strcmp(cfg->option_name[i], gi->option[m].name) == 0) {
                    decided = true;
                    if (cfg->option_on[i] && on < 0) {
                        on = (int)m;
                    }
                }
            }
        }
        if (decided) {
            if (chosen) {
                *chosen = true;
            }
            return on == (int)k;
        }
        return gi->option[k].default_on;
    }
    for (uint32_t i = 0; cfg && i < cfg->option_count; i++) {
        if (strcmp(cfg->option_name[i], name) == 0) {
            if (chosen) {
                *chosen = true;
            }
            return cfg->option_on[i];
        }
    }
    return gi->option[k].default_on;
}

/* The render sizes on offer before the size_step grid picks from them. */
static const O2nSize k_render_sizes[O2N_RENDER_SIZE_MAX] = {
    {1280, 720}, {1152, 648}, {1024, 576}, {960, 540}, {864, 486}, {768, 432},
    {704, 396},  {640, 360},  {576, 324},  {512, 288}, {448, 252}, {416, 234},
};

uint32_t o2n_render_sizes(const O2nGameInfo *gi, O2nSize *out, uint32_t cap)
{
    uint32_t sw = gi->scene_step_w, sh = gi->scene_step_h, n = 0;
    for (uint32_t i = 0; i < O2N_RENDER_SIZE_MAX && n < cap; i++) {
        uint32_t dw = O2N_OUTPUT_WIDTH - k_render_sizes[i].w;
        uint32_t dh = O2N_OUTPUT_HEIGHT - k_render_sizes[i].h;
        if (i == 0 || (sw && sh && dw % sw == 0 && dh % sh == 0 && dw / sw == dh / sh)) {
            out[n++] = k_render_sizes[i];
        }
    }
    return n;
}

uint32_t o2n_render_size_index(const O2nGameInfo *gi, uint32_t w, uint32_t h)
{
    O2nSize list[O2N_RENDER_SIZE_MAX];
    uint32_t n = o2n_render_sizes(gi, list, O2N_RENDER_SIZE_MAX);
    for (uint32_t i = 0; i < n; i++) {
        if (list[i].w <= w && list[i].h <= h) {
            return i;
        }
    }
    return n - 1;
}

int o2n_upscaling_member(const O2nGameInfo *gi, const O2nConfig *cfg)
{
    if (!cfg || !cfg->upscaling[0] || !gi->upscale_group[0]) {
        return -1;
    }
    char name[2 * O2N_OPTION_NAME_MAX];
    o2n_snprintf(name, sizeof(name), "%s:%s", gi->upscale_group, cfg->upscaling);
    return (int)option_ref(gi, name, strlen(name)) - 1;
}

uint32_t o2n_present_upscale(const O2nGameInfo *gi, const O2nConfig *cfg)
{
    if (!cfg || gi->upscale_group[0]) {
        return O2N_UP_NONE;
    }
    return o2n_up_from_name(cfg->upscaling);
}

uint32_t o2n_scene_upscale(const O2nGameInfo *gi, const O2nConfig *cfg)
{
    if (!gi->scene_upscale || o2n_upscaling_member(gi, cfg) < 0) {
        return O2N_UP_NONE;
    }
    return o2n_up_from_name(cfg->upscaling);
}

bool o2n_scene_fxaa(const O2nGameInfo *gi, const O2nConfig *cfg)
{
    if (!gi->scene_fxaa) {
        return false;
    }
    return !gi->scene_fxaa_opt || o2n_option_on(gi, cfg, gi->scene_fxaa_opt - 1, NULL);
}

bool o2n_scene_dynamic(const O2nGameInfo *gi)
{
    if (gi->has_scene_gpu_time) {
        return true;
    }
    for (uint32_t i = 0; i < gi->scene_site_count; i++) {
        if (gi->scene_site[i].mode == O2N_SCENE_DYN || gi->scene_site[i].ranks ||
            gi->scene_site[i].mode == O2N_SCENE_LIVE) {
            return true;
        }
    }
    return false;
}

bool o2n_scene_live(const O2nGameInfo *gi)
{
    for (uint32_t i = 0; i < gi->scene_site_count; i++) {
        if (gi->scene_site[i].mode == O2N_SCENE_LIVE) {
            return true;
        }
    }
    return false;
}

static uint64_t g_live_addr;

void o2n_scene_set_live_addr(uint64_t addr)
{
    g_live_addr = addr;
}

bool o2n_scene_choice(const O2nGameInfo *gi, const O2nConfig *cfg, O2nSceneChoice *choice)
{
    memset(choice, 0, sizeof(*choice));
    if (!gi->scene_site_count) {
        return false;
    }
    O2nConfig def;
    if (!cfg) {
        o2n_config_defaults(&def);
        o2n_config_game_defaults(&def, gi);
        cfg = &def;
    }
    O2nSize list[O2N_RENDER_SIZE_MAX];
    uint32_t n = o2n_render_sizes(gi, list, O2N_RENDER_SIZE_MAX);
    uint32_t ri = o2n_render_size_index(gi, cfg->render_w, cfg->render_h);
    choice->on = true;
    choice->rw = list[ri].w;
    choice->rh = list[ri].h;
    /* An upscaler upscales the scene to the full picture; without one the
       picture is the render size, which the runtime stretches to the
       screen. The game's buffers are made for the picture. */
    choice->upscaler = o2n_upscaling_member(gi, cfg) >= 0;
    choice->pw = choice->upscaler ? list[0].w : choice->rw;
    choice->ph = choice->upscaler ? list[0].h : choice->rh;
    choice->cap = gi->scene_step_w ? (uint16_t)((choice->pw - choice->rw) / gi->scene_step_w) : 0;
    choice->steps = choice->cap;
    choice->fw = choice->rw;
    choice->fh = choice->rh;
    /* Dynamic resolution needs a frame rate to aim for (the fps limit) and
       a floor below the render size. */
    choice->fps = (uint16_t)cfg->fps_limit;
    choice->aim = gi->scene_aim ? gi->scene_aim : 100;
    choice->fps_budget = (float)choice->fps * 100.0f / (float)choice->aim;
    uint32_t fi = o2n_render_size_index(gi, cfg->floor_w, cfg->floor_h);
    if (fi == 0 && n > 1) {
        fi = 1; /* the floor is never the largest size */
    }
    if (cfg->dynamic && choice->fps && fi > ri && o2n_scene_dynamic(gi)) {
        choice->dyn = true;
        choice->fw = list[fi].w;
        choice->fh = list[fi].h;
        choice->steps = (uint16_t)((choice->pw - choice->fw) / gi->scene_step_w);
    }
    return true;
}

int o2n_patch_plan(const O2nGameInfo *gi, const O2nConfig *cfg, O2nSceneChoice *choice,
                   O2nPatch *out, uint32_t cap, uint32_t *scene_words, char *err, size_t errsz)
{
    memset(choice, 0, sizeof(*choice));
    *scene_words = 0;
    uint32_t n = 0;
    for (uint32_t i = 0; i < gi->patch_count; i++) {
        const O2nPatch *p = &gi->patch[i];
        if (p->option && !o2n_option_on(gi, cfg, p->option - 1u, NULL)) {
            continue;
        }
        if (n >= cap) {
            o2n_snprintf(err, errsz, "patch %s+0x%x: no room for it (%u words)", p->module,
                         p->offset, cap);
            return -1;
        }
        out[n++] = *p;
    }
    int ns = o2n_scene_patches(gi, cfg, choice, out + n, cap - n, err, errsz);
    if (ns < 0) {
        return -1;
    }
    n += (uint32_t)ns;
    *scene_words = (uint32_t)ns;
    for (uint32_t i = 0; i < n; i++) {
        for (uint32_t j = i + 1; j < n; j++) {
            if (out[i].offset == out[j].offset && strcmp(out[i].module, out[j].module) == 0) {
                o2n_snprintf(err, errsz, "%s+0x%x is patched twice (by '%s' and '%s')",
                             out[i].module, out[i].offset, out[i].note, out[j].note);
                return -1;
            }
        }
    }
    return (int)n;
}

int o2n_scene_patches(const O2nGameInfo *gi, const O2nConfig *cfg, O2nSceneChoice *choice,
                      O2nPatch *out, uint32_t cap, char *err, size_t errsz)
{
    if (!o2n_scene_choice(gi, cfg, choice)) {
        return 0;
    }
    uint32_t n = 0;
    for (uint32_t i = 0; i < gi->scene_site_count; i++) {
        const O2nSceneSite *st = &gi->scene_site[i];
        if ((st->mode == O2N_SCENE_DYN || st->mode == O2N_SCENE_FPS ||
             st->mode == O2N_SCENE_FLOOR) &&
            !choice->dyn) {
            continue; /* the game's own word while the size is fixed */
        }
        if (n >= cap) {
            o2n_snprintf(err, errsz, "scene_size %s+0x%x: no room for it (%u word(s) left)",
                         st->site.module, st->site.offset, cap);
            return -1;
        }
        O2nPatch p = st->site;
        p.option = 0;
        if (st->mode == O2N_SCENE_LIVE) {
            /* The live scene size's address, half by half. */
            p.new_word = (uint32_t)(g_live_addr >> (st->half ? 32 : 0));
            out[n++] = p;
            continue;
        }
        if (st->mode == O2N_SCENE_FLOOR) {
            /* The floor as a fraction of the render size, the most the
               game's controller grows the scene to. Without an upscaler the
               picture is the render size; with one, the game scales its
               controller's sizes by the render size over the picture
               (scene_size lines), so the floor keeps its own size. */
            float f = (float)choice->fw / (float)choice->rw;
            uint32_t bits;
            memcpy(&bits, &f, 4);
            uint32_t v = st->half ? bits >> 16 : bits & 0xffffu;
            p.new_word = (p.new_word & ~(0xffffu << 5)) | (v << 5);
            out[n++] = p;
            continue;
        }
        if (st->mode != O2N_SCENE_FIXED && st->mode != O2N_SCENE_DYN) {
            uint32_t v, steps = choice->steps, cap = choice->cap;
            if (st->mode == O2N_SCENE_FPS) {
                v = choice->fps;
            } else {
                /* Handheld and docked sites both take the picture. */
                v = st->height ? choice->ph : choice->pw;
            }
            if (st->ranks) {
                /* From the render size (the cap), rank/ranks of the way down
                   to the floor, rounded to whole steps. */
                uint32_t k = cap + (2 * (steps - cap) * st->rank + st->ranks) / (2u * st->ranks);
                v -= k * (st->height ? gi->scene_step_h : gi->scene_step_w);
            }
            if (st->as_float && p.new_word == 0) {
                float f = st->mode == O2N_SCENE_FPS ? choice->fps_budget : (float)v;
                memcpy(&p.new_word, &f, 4);
                out[n++] = p;
                continue;
            }
            if (p.new_word == 0) {
                p.new_word = v;
                out[n++] = p;
                continue;
            }
            if (st->as_float) {
                float f = (float)v;
                uint32_t bits;
                memcpy(&bits, &f, 4);
                if (st->mode == O2N_SCENE_FPS) {
                    /* A movz holds the float's high 16 bits: the budget
                       rounds toward 0, a frame rate a little lower (with
                       scene_aim 90 at 30 fps: 33.25, 90.2% of a frame). */
                    f = choice->fps_budget;
                    memcpy(&bits, &f, 4);
                    bits &= ~0xffffu;
                }
                if (bits & 0xffff) {
                    o2n_snprintf(err, errsz,
                                 "scene_size %s+0x%x: %u.0 is not a float one movz can load "
                                 "(its low 16 bits are not 0)",
                                 st->site.module, st->site.offset, v);
                    return -1;
                }
                v = bits >> 16;
            }
            p.new_word = (p.new_word & ~(0xffffu << 5)) | (v << 5);
        }
        out[n++] = p;
    }
    return (int)n;
}
