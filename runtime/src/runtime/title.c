/* P3R fork (sf349x): the runtime out of its own title. See o2n/title.h. */
#include <switch.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "o2n/config.h"
#include "o2n/portfs.h"
#include "o2n/title.h"

#define NONE 0xFFFFFFFFu
#define TABLE_MAX (4u << 20)
#define FILES_MAX 4096u

typedef struct {
    FsStorage st;
    O2nTitleFile *f;
    uint32_t n;
} Tree;

static Tree g_port, g_game;
static bool g_on;
static char g_note[400];
static char g_folder[32] = O2N_TITLE_FOLDER;
static const char *g_loose;
#define LOOSE O2N_GAMES_DIR "/" O2N_TITLE_FOLDER "/updates/262144/romfs"

/* The files of a RomFS from its own tables (header: ten u64: its size, then place and size of the folders' hash table, the folders, the
   files' hash table, the files, and where the data begins). Folders and files are walked entry after entry: the order does not matter. */
static bool list(Tree *t)
{
    u64 h[10];
    if (R_FAILED(fsStorageRead(&t->st, 0, h, sizeof(h))) || h[0] != 0x50 || !h[4] || h[4] > TABLE_MAX || h[8] > TABLE_MAX) {
        return false;
    }
    u8 *dirs = malloc(h[4] + 4), *files = malloc(h[8] + 4);
    t->f = calloc(FILES_MAX, sizeof(*t->f));
    bool ok = dirs && files && t->f && R_SUCCEEDED(fsStorageRead(&t->st, (s64)h[3], dirs, h[4])) &&
              (!h[8] || R_SUCCEEDED(fsStorageRead(&t->st, (s64)h[7], files, h[8])));
    for (u32 at = 0; ok && at + 32 <= h[8];) {
        const romfs_file *e = (const romfs_file *)(files + at);
        char path[O2N_PATH_MAX];
        size_t end = sizeof(path) - 1;
        path[end] = 0;
        ok = t->n < FILES_MAX && at + 32ull + e->nameLen <= h[8] && e->nameLen < end;
        if (!ok) {
            break;
        }
        end -= e->nameLen;
        memcpy(path + end, e->name, e->nameLen);
        for (u32 d = e->parent, deep = 0; ok && d; deep++) { /* the root is entry 0 and has no name */
            const romfs_dir *p = (const romfs_dir *)(dirs + d);
            ok = deep < 32 && d + 24ull <= h[4] && d + 24ull + p->nameLen <= h[4] && p->nameLen + 1 < end;
            if (ok) {
                path[--end] = '/';
                end -= p->nameLen;
                memcpy(path + end, p->name, p->nameLen);
                d = p->parent;
            }
        }
        if (ok) {
            O2nTitleFile *o = &t->f[t->n++];
            o->path = strdup(path + end);
            o->at = h[9] + e->dataOff;
            o->size = e->dataSize;
            o->session = t->st.s.session;
            o->object = t->st.s.object_id;
            ok = o->path != NULL;
        }
        at += 32 + ((e->nameLen + 3u) & ~3u);
    }
    free(dirs);
    free(files);
    return ok;
}

const O2nTitleFile *o2n_title_files(bool game, uint32_t *n)
{
    const Tree *t = game ? &g_game : &g_port;
    *n = t->n;
    return t->f;
}

const O2nTitleFile *o2n_title_port_file(const char *path)
{
    for (u32 i = 0; i < g_port.n; i++) {
        if (strcmp(g_port.f[i].path, path) == 0) {
            return &g_port.f[i];
        }
    }
    return NULL;
}

bool o2n_title(void)
{
    return g_on;
}

const char *o2n_title_note(void)
{
    return g_note;
}

/* (sf349za) What the console knows of the title's add-on contents, and its order to look up where number 1 lies: OpenDataStorageByDataId finds a content only
   after that (nn::fs::MountAddOnContent asks for it as well). aoc:u, commands 2, 3 and 7; each takes the process's own number. */
typedef struct {
    Result open, count, prepare;
    uint32_t n, first[4];
} Asked;

static void ask_aoc(Asked *a, uint32_t index)
{
    Service s;
    a->open = smGetService(&s, "aoc:u");
    if (R_FAILED(a->open)) {
        return;
    }
    const uint64_t pid = 0;
    a->count = serviceDispatchInOut(&s, 2, pid, a->n, .in_send_pid = true);
    const struct {
        uint32_t from, most;
        uint64_t pid;
    } l = {0, 4, 0};
    uint32_t got = 0;
    serviceDispatchInOut(&s, 3, l, got, .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_Out}, .buffers = {{a->first, sizeof(a->first)}}, .in_send_pid = true);
    const struct {
        uint32_t index, pad;
        uint64_t pid;
    } in = {index, 0, 0};
    a->prepare = serviceDispatchIn(&s, 7, in, .in_send_pid = true);
    serviceClose(&s);
}

const char *o2n_title_folder(void)
{
    return g_folder;
}

const char *o2n_title_loose(void)
{
    return g_loose;
}

bool o2n_title_open(uint64_t pid)
{
    struct stat st;
    char dir[O2N_PATH_MAX];
    if (pid != O2N_TITLE_ID) {
        snprintf(g_folder, sizeof(g_folder), O2N_TITLE_FOLDER "-%016lx", (unsigned long)pid);
    }
    snprintf(dir, sizeof(dir), O2N_GAMES_DIR "/%s", g_folder);
    const u64 data = pid + 0x1001;
    Result rc = fsOpenDataStorageByCurrentProcess(&g_port.st);
    if (R_FAILED(rc)) {
        return false; /* no RomFS: the title of before */
    }
    char flag[O2N_PATH_MAX + 8];
    snprintf(flag, sizeof(flag), "%s/loose", dir);
    if (stat(flag, &st) == 0) {
        snprintf(g_note, sizeof(g_note), "title: the card's folder holds \"loose\": its files are taken, not the title's");
        fsStorageClose(&g_port.st);
        return false;
    }
    if (!list(&g_port) || !o2n_title_port_file(O2N_GAME_INFO_NAME) || R_FAILED(romfsMountFromStorage(g_port.st, 0, "port0")) || !o2n_portfs_start("port0:", "port")) { /* (7.32) portfs: its large files lie packed */
        snprintf(g_note, sizeof(g_note), "title: its RomFS does not hold the port's files (%u listed)", g_port.n);
        return false;
    }
    /* the game's files: where the installer put them, card or console */
    Asked aoc = {0};
    ask_aoc(&aoc, 1u);
    static const NcmStorageId where[] = {NcmStorageId_None, NcmStorageId_SdCard, NcmStorageId_BuiltInUser};
    Result last[3] = {0};
    int k = 0;
    while (k < 3 && R_FAILED(last[k] = fsOpenDataStorageByDataId(&g_game.st, data, where[k]))) {
        k++;
    }
    bool game = k < 3 && list(&g_game) && R_SUCCEEDED(romfsMountFromStorage(g_game.st, 0, "gamefs"));
    if (!game) {
        g_game.n = 0;
        if (stat(LOOSE "/xrd777/Content/Paks/pakchunk0-Sage.ucas", &st) == 0) {
            g_loose = LOOSE;
        }
    }
    snprintf(g_note, sizeof(g_note), "title: %u files of the port, %u of the game (content %016lx, place %d; answers 0x%x 0x%x 0x%x; aoc:u 0x%x, %u contents 0x%x, the first %u, prepared 0x%x)%s",
             g_port.n, g_game.n, (unsigned long)data, k < 3 ? (int)where[k] : -1, last[0], last[1], last[2], aoc.open, aoc.n, aoc.count, aoc.first[0], aoc.prepare,
             game ? "" : g_loose ? ": the game's files are taken from the card's folder" : ": THE GAME'S FILES ARE NOT INSTALLED");
    mkdir("sdmc:/switch", 0777); /* a card nothing else has used yet */
    mkdir(O2N_SD_ROOT, 0777);
    mkdir(O2N_GAMES_DIR, 0777);
    mkdir(dir, 0777);
    g_on = true;
    return true;
}
