/* P3R fork (7.32): the mods' lists of changes to the game's own things, read before the game starts. See o2n/objects.h. */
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
#include "o2n/objects.h"

#define LIST "objects.txt"
#define FILE_OF "scripts.bin"
#define LIST_MOST (8u << 20)
#define LINES_MOST 65536u
#define THINGS_MOST 512u

typedef struct {
    const char *thing;
    O2nObjLine l;
    uint32_t no; /* in the order they are to be made */
} Raw;

static Raw *g_raw;
static uint32_t g_n, g_cap;
static O2nObjLine *g_line;
static O2nObjThing *g_thing;
static uint32_t g_things;

bool o2n_objects_there(const char *dir)
{
    char path[O2N_PATH_MAX * 2u + 24u];
    snprintf(path, sizeof(path), "%s/mods", dir);
    DIR *const d = opendir(path);
    bool there = false;
    for (struct dirent *e; d && !there && (e = readdir(d)) != NULL;) {
        there = e->d_name[0] != '.' && e->d_type == DT_DIR;
    }
    if (d) {
        closedir(d);
    }
    return there;
}

static bool add(const char *thing, const char *words, const char *way, const char *value)
{
    if (g_n == g_cap) {
        const uint32_t cap = g_cap ? g_cap * 2u : 1024u;
        Raw *const r = cap <= LINES_MOST ? realloc(g_raw, cap * sizeof(*r)) : NULL;
        if (!r) {
            return false;
        }
        g_raw = r;
        g_cap = cap;
    }
    g_raw[g_n] = (Raw){thing, {strcmp(words, "-") == 0 ? NULL : words, way, value}, g_n};
    g_n++;
    return true;
}

static O2nRomfsHandle g_h[O2N_MODS_MAX];
static uint64_t g_size[O2N_MODS_MAX];
static uint32_t g_files;

/* The mod's file of scripts, opened at the first line that needs it: its number, or -1. */
static int32_t file_of(const char *dir, const char *id)
{
    static char card[FS_MAX_PATH]; /* the call sends all of it */
    memset(card, 0, sizeof(card));
    snprintf(card, sizeof(card), "%s/mods/%s/" FILE_OF, dir + 5, id);
    FsFileSystem *const sd = fsdevGetDeviceFileSystem("sdmc");
    FsFile file;
    s64 size = 0;
    if (!sd || g_files == O2N_MODS_MAX || R_FAILED(fsFsOpenFile(sd, card, FsOpenMode_Read, &file))) {
        O2N_ERR("objects: %s: " FILE_OF " cannot be opened", id);
        return -1;
    }
    if (R_FAILED(fsFileGetSize(&file, &size))) {
        O2N_ERR("objects: %s: " FILE_OF " cannot be read", id);
        fsFileClose(&file);
        return -1;
    }
    g_size[g_files] = (uint64_t)size;
    g_h[g_files] = (O2nRomfsHandle){.session = file.s.session, .object = file.s.object_id};
    o2n_objects_files(g_h, g_files + 1u);
    return (int32_t)g_files++;
}

/* "@<place> <size>" with the number of the file before it; NULL: it is none. */
static const char *in_file(const char *v, int32_t file)
{
    char *end, *end2, *s = NULL;
    const unsigned long long at = strtoull(v + 1, &end, 10), size = *end == ' ' ? strtoull(end + 1, &end2, 10) : 0;
    if (size && !*end2 && file >= 0 && at <= g_size[file] && size <= g_size[file] - at) {
        const size_t n = strlen(v) + 14u;
        s = malloc(n);
        if (s) {
            snprintf(s, n, "@%d %s", (int)file, v + 1);
        }
    }
    return s;
}

/* Of one mod. Its text stays where it is read to: the lines point into it. */
static void read_list(const char *dir, const char *id)
{
    char path[O2N_PATH_MAX * 2u + 24u];
    snprintf(path, sizeof(path), "%s/mods/%s/" LIST, dir, id);
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
        return;
    }
    char *const text = st.st_size > 0 && st.st_size < (off_t)LIST_MOST ? malloc((size_t)st.st_size + 1u) : NULL;
    FILE *const f = text ? fopen(path, "r") : NULL;
    if (!f || fread(text, 1, (size_t)st.st_size, f) != (size_t)st.st_size) {
        O2N_ERR("objects: %s: " LIST " cannot be read", id);
        if (f) {
            fclose(f);
        }
        free(text);
        return;
    }
    fclose(f);
    text[st.st_size] = 0;
    const uint32_t before = g_n;
    uint32_t bad = 0, no = 0;
    int32_t file = -2; /* not asked for yet */
    for (char *l = text, *next; l && *l; l = next) {
        next = strchr(l, '\n');
        if (next) {
            *next++ = 0;
        }
        l[strcspn(l, "\r")] = 0;
        if (!no++) {
            if (strcmp(l, "objects 1") != 0) {
                O2N_ERR("objects: %s: " LIST " is of another kind (its first line)", id);
                break;
            }
            continue;
        }
        if (!*l) {
            continue;
        }
        char *part[5] = {l};
        uint32_t k = 1;
        for (char *p = l; k < 5u && (p = strchr(p, '\t')) != NULL; k++) {
            *p++ = 0;
            part[k] = p;
        }
        if (k < 5u || !part[0][0] || !part[1][0] || !part[3][0]) {
            bad++;
            continue;
        }
        const char *value = part[4];
        if (strcmp(part[1], "@hero") == 0) {
            if (strcmp(part[3], "wears") == 0) {
                o2n_objects_hero((uint32_t)strtoul(value, NULL, 10));
            }
            continue;
        }
        if (value[0] == '@') {
            file = file == -2 ? file_of(dir, id) : file;
            value = in_file(value, file);
            if (!value) {
                bad++;
                continue;
            }
        }
        if (!add(part[1], part[0], part[3], value)) {
            O2N_ERR("objects: no room for more than %u changes", g_n);
            break;
        }
    }
    O2N_HEAD("objects: %s: %u changes", id, g_n - before);
    if (bad) {
        O2N_ERR("objects: %s: %u lines of " LIST " are not as they should be and are left out", id, bad);
    }
}

static int by_thing(const void *a, const void *b)
{
    const Raw *const x = a, *const y = b;
    const int c = strcasecmp(x->thing, y->thing);
    return c ? c : x->no < y->no ? -1 : 1;
}

uint32_t o2n_objects_read(const char *dir)
{
    if (strncmp(dir, "sdmc:/", 6) != 0) {
        return 0;
    }
    uint32_t mods = 0;
    while (mods < O2N_MODS_MAX && o2n_mods_live(mods)) {
        mods++;
    }
    while (mods) { /* what is said last stays: the first mod speaks last */
        read_list(dir, o2n_mods_live(--mods));
    }
    if (!g_n) {
        return 0;
    }
    qsort(g_raw, g_n, sizeof(*g_raw), by_thing);
    g_line = malloc(g_n * sizeof(*g_line));
    g_thing = calloc(THINGS_MOST, sizeof(*g_thing));
    for (uint32_t i = 0; g_line && g_thing && i < g_n; i++) {
        O2nObjThing *t = g_things ? &g_thing[g_things - 1u] : NULL;
        if (!i || strcasecmp(g_raw[i].thing, g_raw[i - 1u].thing) != 0) {
            if (g_things == THINGS_MOST) {
                O2N_ERR("objects: no room for more than %u things", THINGS_MOST);
                break;
            }
            /* "/Game/A/B.B": the thing B in the package /Game/A/B */
            t = &g_thing[g_things++];
            const char *const s = g_raw[i].thing, *const slash = strrchr(s, '/'), *const dot = strrchr(s, '.');
            t->first = i;
            t->name = s;
            if (slash) {
                char *const path = strdup(s);
                t->name = dot && dot > slash ? dot + 1 : slash + 1;
                if (path && dot && dot > slash) {
                    path[dot - s] = 0;
                }
                t->path = path;
            }
        }
        g_line[i] = g_raw[i].l;
        t->n++;
    }
    free(g_raw);
    g_raw = NULL;
    if (!g_line || !g_thing) {
        return 0;
    }
    o2n_objects_lists(g_thing, g_things, g_line, g_n);
    return g_n;
}

extern volatile uint32_t g_o2n_ob_slots;
extern volatile uint32_t g_o2n_ob_done, g_o2n_ob_made, g_o2n_ob_lost, g_o2n_ob_seen, g_o2n_ob_line;

void o2n_objects_tick(void)
{
    static uint32_t told, slots;
    if (g_o2n_ob_slots != slots) {
        slots = g_o2n_ob_slots;
        O2N_HEAD("objects: %u places of models had no material; another of the model's stands in", slots);
    }
    const uint32_t seen = g_o2n_ob_seen, lost = g_o2n_ob_lost, line = g_o2n_ob_line;
    if (seen == told) {
        return;
    }
    told = seen;
    if (!lost || !line || line > g_n) {
        O2N_HEAD("objects: %u things changed so far, %u changes, %u of it made anew", seen, g_o2n_ob_done, g_o2n_ob_made);
        return;
    }
    const O2nObjLine *const l = &g_line[line - 1u];
    O2N_HEAD("objects: %u things changed so far, %u changes, %u of it made anew; %u had no place, the last one %s = %.40s", seen, g_o2n_ob_done, g_o2n_ob_made, lost, l->way, l->value);
}
