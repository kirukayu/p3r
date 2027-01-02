/* P3R fork (7.32): the mods' lists of sounds, read before the game starts. See o2n/sounds.h. */
#include <switch.h>

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "o2n/config.h"
#include "o2n/log.h"
#include "o2n/mods.h"
#include "o2n/sounds.h"
#include "o2n/util.h"

#define LIST "sound.txt"
#define FILE_OF "sound.bin"
#define FIELDS 13u
#define MORE 14u
#define LIST_MOST (8u << 20)

static O2nSound *g_s;
static O2nSoundGroup *g_g;
static uint32_t g_n, g_ng, g_cap;
static O2nRomfsHandle g_h[O2N_MODS_MAX];
static uint64_t g_size[O2N_MODS_MAX];
static uint32_t g_files;

bool o2n_sounds_there(const char *dir)
{
    char path[O2N_PATH_MAX * 2u + 16u];
    snprintf(path, sizeof(path), "%s/mods", dir);
    DIR *const d = opendir(path);
    if (!d) {
        return false;
    }
    bool there = false;
    struct dirent *e;
    while (!there && (e = readdir(d)) != NULL) {
        struct stat st;
        if (e->d_name[0] != '.' && e->d_type == DT_DIR && (size_t)snprintf(path, sizeof(path), "%s/mods/%s/" LIST, dir, e->d_name) < sizeof(path)) {
            there = stat(path, &st) == 0 && S_ISREG(st.st_mode);
        }
    }
    closedir(d);
    return there;
}

static bool number(const char *s, uint64_t most, uint64_t *v)
{
    if (*s < '0' || *s > '9') {
        return false;
    }
    for (*v = 0; *s >= '0' && *s <= '9'; s++) {
        *v = *v * 10u + (uint64_t)(*s - '0');
        if (*v > most) {
            return false;
        }
    }
    return !*s;
}

/* A line into *s, its cue's key into *key; false: it is not one. */
static bool line_of(char *l, O2nSound *s, uint64_t *key, bool *turn, bool *battle, uint32_t file)
{
    char *f[MORE];
    uint32_t n = 0;
    for (char *p = l; n < MORE; p++) {
        f[n++] = p;
        p = strchr(p, '\t');
        if (!p) {
            break;
        }
        *p = 0;
    }
    uint64_t at, size, channels, rate, samples, loops, theme = 0;
    if (n < FIELDS || (n > FIELDS && !number(f[FIELDS], UINT16_MAX, &theme)) || !f[0][0] || !f[1][0] || !number(f[2], INT64_MAX, &at) || !number(f[3], UINT32_MAX, &size) || !number(f[5], 2u, &channels) ||
        !number(f[6], 48000u, &rate) || !number(f[7], INT32_MAX, &samples) || !number(f[8], 1u, &loops)) {
        return false;
    }
    char *end = NULL;
    const float volume = strtof(f[9], &end);
    const bool adx = strcmp(f[4], "adx") == 0;
    const uint8_t how = strcmp(f[4], "none") == 0 ? O2N_SND_NONE : strcmp(f[4], "on") == 0 ? O2N_SND_ON : O2N_SND_FILE;
    if (end == f[9] || *end || !(volume >= 0.0f && volume <= 16.0f)) {
        return false;
    }
    if (how == O2N_SND_FILE && ((!adx && strcmp(f[4], "hca") != 0) || !channels || rate < 4000u || !samples || size < 32u || at + size > g_size[file])) {
        return false;
    }
    memset(s, 0, sizeof(*s));
    s->how = how;
    s->theme = (uint16_t)theme;
    s->at = at;
    s->size = (uint32_t)size;
    s->samples = (uint32_t)samples;
    s->rate = (uint32_t)rate;
    s->volume = volume;
    s->file = (uint8_t)file;
    s->channels = (uint8_t)channels;
    s->adx = adx;
    s->loops = (uint8_t)loops;
    for (char *c = f[10]; *c >= '0' && *c <= '9' && s->ncats < O2N_SND_CATS;) {
        const unsigned long v = strtoul(c, &c, 10);
        if (v < 256u) {
            s->cats[s->ncats++] = (uint8_t)v;
        }
        c += *c == ',';
    }
    *turn = strcmp(f[11], "turn") == 0;
    *key = o2n_sounds_key(f[0], "", f[1], UINT32_MAX); /* "@en" stands in the name itself */
    *battle = o2n_sounds_of_battle(f[0], f[1]);
    return true;
}

static bool room(void)
{
    if (g_n < g_cap) {
        return true;
    }
    const uint32_t cap = g_cap ? g_cap * 2u : 1024u;
    if (g_cap >= O2N_SND_MOST) {
        return false;
    }
    O2nSound *const s = realloc(g_s, cap * sizeof(*s));
    g_s = s ? s : g_s;
    O2nSoundGroup *const g = s ? realloc(g_g, cap * sizeof(*g)) : NULL;
    g_g = g ? g : g_g;
    if (!s || !g) {
        return false;
    }
    g_cap = cap;
    return true;
}

static int by_key(const void *a, const void *b)
{
    const uint64_t x = ((const O2nSoundGroup *)a)->key, y = ((const O2nSoundGroup *)b)->key;
    return x < y ? -1 : x > y;
}

/* Of one mod. The groups of the mods before it are sorted already. */
static void read_list(const char *dir, const char *id)
{
    char path[O2N_PATH_MAX * 2u + 16u];
    snprintf(path, sizeof(path), "%s/mods/%s/" LIST, dir, id);
    FILE *const f = fopen(path, "rb");
    if (!f) {
        return; /* it has none */
    }
    fseek(f, 0, SEEK_END);
    const long n = ftell(f);
    rewind(f);
    char *const text = n > 0 && n <= (long)LIST_MOST ? malloc((size_t)n + 1u) : NULL;
    const bool read = text && fread(text, 1, (size_t)n, f) == (size_t)n;
    fclose(f);
    if (!read) {
        O2N_ERR("sounds: %s: " LIST " cannot be read", id);
        free(text);
        return;
    }
    text[n] = 0;
    static char card[FS_MAX_PATH]; /* the call sends all of it */
    memset(card, 0, sizeof(card));
    snprintf(card, sizeof(card), "%s/mods/%s/" FILE_OF, dir + 5, id);
    FsFileSystem *const sd = fsdevGetDeviceFileSystem("sdmc");
    FsFile file;
    s64 size = 0;
    if (!sd || R_FAILED(fsFsOpenFile(sd, card, FsOpenMode_Read, &file))) {
        O2N_ERR("sounds: %s: " FILE_OF " cannot be opened", id);
        free(text);
        return;
    }
    if (R_FAILED(fsFileGetSize(&file, &size)) || strncmp(text, "sound 1", 7) != 0) {
        O2N_ERR("sounds: %s: " LIST " is of another kind, or " FILE_OF " cannot be read", id);
        fsFileClose(&file);
        free(text);
        return;
    }
    const uint32_t no = g_files++, before = g_n, sorted = g_ng;
    g_size[no] = (uint64_t)size;
    g_h[no] = (O2nRomfsHandle){.session = file.s.session, .object = file.s.object_id};
    uint32_t bad = 0, taken = 0;
    uint64_t last = 0;
    bool open = false; /* the line before this one is of a group of this mod */
    for (char *l = strchr(text, '\n'), *next; l; l = next) {
        l++;
        next = strchr(l, '\n');
        if (next) {
            *next = 0;
        }
        l[strcspn(l, "\r")] = 0;
        if (!*l) {
            continue;
        }
        O2nSound s;
        uint64_t key;
        bool turn, battle;
        if (!line_of(l, &s, &key, &turn, &battle, no)) {
            bad++;
            open = false;
            continue;
        }
        const bool same = open && key == last;
        if (!same) {
            const O2nSoundGroup want = {.key = key};
            bool old = !battle && bsearch(&want, g_g, sorted, sizeof(*g_g), by_key) != NULL; /* a mod before this one has the cue */
            for (uint32_t i = sorted; !battle && !old && i < g_ng; i++) {
                old = g_g[i].key == key; /* or this one, further up */
            }
            last = key;
            open = !old;
            if (old) {
                taken++;
                continue;
            }
        }
        if (!room() || g_n >= O2N_SND_MOST) {
            O2N_HEAD("sounds: %s: no room for more than %u sounds", id, g_n);
            break;
        }
        if (!same) {
            g_g[g_ng++] = (O2nSoundGroup){.key = key, .first = g_n, .last = UINT16_MAX, .turn = turn};
        }
        g_g[g_ng - 1u].n++;
        snprintf(s.path, sizeof(s.path), O2N_SND_PATH "%u", g_n);
        g_s[g_n++] = s;
    }
    free(text);
    qsort(g_g, g_ng, sizeof(*g_g), by_key);
    O2N_HEAD("sounds: %s: %u sounds for %u cues%s", id, g_n - before, g_ng - sorted, taken ? "; some cues are another mod's already" : "");
    if (bad) {
        O2N_ERR("sounds: %s: %u lines of " LIST " are not as they should be and are left out", id, bad);
    }
}

void o2n_sounds_start(const char *dir)
{
    const u64 t0 = armGetSystemTick();
    if (strncmp(dir, "sdmc:/", 6) != 0) {
        return;
    }
    const char *id;
    for (uint32_t i = 0; i < O2N_MODS_MAX && (id = o2n_mods_live(i)) != NULL; i++) {
        read_list(dir, id);
    }
    if (g_ng) {
        o2n_sounds_set(g_s, g_n, g_g, g_ng, g_h);
        O2N_INFO("sounds: %u cues of the game play sounds of mods (%u files, read in %lu ms)", g_ng, g_files, (unsigned long)(armTicksToNs(armGetSystemTick() - t0) / 1000000u));
    }
}
