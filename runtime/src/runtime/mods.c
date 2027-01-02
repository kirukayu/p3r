/* P3R fork (7.32): mods from the card. See o2n/mods.h. */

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
#include "o2n/own.h"
#include "o2n/romfs.h"
#include "o2n/util.h"
#include "modorder.h"

#define ID_LEN 64u
#define NAME_LEN 49u
#define WHY_LEN 128u
#define DEPTH 12
#define BUF 0x10000u
#define PAKS "xrd777/Content/Paks/"
#define SURE_NS 30000000000ull /* a set of mods has started once the game has run so long */
#define FALLS 2u               /* so often it fell before that, in a row */
#define TRIES 4u               /* or ended so early, and nobody saw why: closed by hand, or it stood still */

typedef struct {
    char id[ID_LEN]; /* its folder */
    char name[NAME_LEN];
    char version[24];
    char of[NAME_LEN];  /* the mod this is a part of, by its name; the first sign 0: none */
    char why[WHY_LEN]; /* what is wrong with it */
    bool on, bad;
    int32_t live; /* its place among those of this run, from 0; -1: not in it */
} Mod;

typedef struct {
    char *path;
    FsFile file;
    uint64_t size;
} File;

typedef struct { /* one file of a folder of archives, before the archives are put together */
    char name[256];
    char card[FS_MAX_PATH];
} Found;

static Mod g_mod[O2N_MODS_MAX];
static uint32_t g_mods;
static int32_t g_whole[O2N_MODS_MAX]; /* of each part the mod itself, by its place in g_mod; -1: it is no part, or the mod is not there */
static char g_dir[O2N_PATH_MAX];                               /* the game's folder */
static char g_list[O2N_PATH_MAX], g_list_new[O2N_PATH_MAX], g_begun[O2N_PATH_MAX]; /* mods.ini, mods.ini.new, mods.start */
static File g_file[O2N_MODS_FILES];
static O2nModFile g_out[O2N_MODS_FILES];
static uint32_t g_files;
static uint64_t g_id[O2N_MODS_FILES]; /* the containers' numbers, for two of one number */
static uint32_t g_ids;
static bool g_armed;     /* mods.start lies there for this run */
static uint64_t g_set;   /* and what stands in it: which mods, how often they fell, how often they were tried */
static unsigned g_fell, g_tried;
static bool g_held;      /* the set is left out in this run and the next ones, until something is changed */
static Found *g_found;
static uint32_t g_nfound;
static uint8_t *g_buf;

/* --- reading -------------------------------------------------------------- */

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint64_t le64(const uint8_t *p)
{
    return le32(p) | (uint64_t)le32(p + 4) << 32;
}

static bool get(FsFile *f, uint64_t at, void *to, uint64_t n)
{
    u64 got = 0;
    return R_SUCCEEDED(fsFileRead(f, (s64)at, to, n, FsReadOption_None, &got)) && got == n;
}

/* The SHA-1 of n bytes at `at` is `want`. */
static bool sha1_is(FsFile *f, uint64_t at, uint64_t n, const uint8_t *want)
{
    Sha1Context c;
    sha1ContextCreate(&c);
    while (n) {
        const uint64_t k = n < BUF ? n : BUF;
        if (!get(f, at, g_buf, k)) {
            return false;
        }
        sha1ContextUpdate(&c, g_buf, k);
        at += k;
        n -= k;
    }
    uint8_t h[SHA1_HASH_SIZE];
    sha1ContextGetHash(&c, h);
    return memcmp(h, want, sizeof(h)) == 0;
}

static bool ends(const char *s, const char *tail)
{
    const size_t a = strlen(s), b = strlen(tail);
    return a >= b && strcasecmp(s + a - b, tail) == 0;
}

/* Only what the menu's font has; false when nothing is left. */
static bool clean(char *to, size_t cap, const char *s)
{
    size_t n = 0;
    for (; *s && n + 1u < cap; s++) {
        const char c = *s == '_' ? ' ' : *s;
        const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || (c && strchr("%.,:/+-", c));
        if (letter || (c == ' ' && n && to[n - 1u] != ' ')) {
            to[n++] = c;
        }
    }
    while (n && to[n - 1u] == ' ') {
        n--;
    }
    to[n] = 0;
    return n != 0;
}

/* --- the archives --------------------------------------------------------- */

/* An .pak the engine (4.27) takes. It reads the end of the file first and stops the program over a sum that is wrong, so all it reads at the start is read here. */
static const char *pak_check(FsFile *f, uint64_t size)
{
    enum { METHODS = 5, METHOD = 32, HEAD = 16 + 1 + 4 + 4 + 8 + 8 + 20 };
    uint8_t e[HEAD + 1 + METHODS * METHOD];
    const uint32_t whole = HEAD + METHODS * METHOD;
    if (size < whole + 1u || !get(f, size - whole - 1u, e, whole + 1u)) {
        return "is too short for a .pak";
    }
    const uint8_t *h = e + 1; /* version 9 has a byte more */
    if (le32(h + 17) != 0x5A6F12E1u) {
        h = e;
        if (le32(h + 17) != 0x5A6F12E1u || le32(h + 21) != 9u) {
            return "is not a .pak of Unreal Engine 4.23 to 4.27";
        }
    }
    const uint32_t version = le32(h + 21);
    if (version < 8u || version > 11u || (version == 9u) != (h == e)) {
        return "is a .pak of another version (8 to 11 go)";
    }
    if (h[16]) {
        return "has an encrypted index";
    }
    if (version == 9u && h[HEAD]) {
        return "has a frozen index";
    }
    const uint8_t *m = h + HEAD + (version == 9u ? 1 : 0);
    for (uint32_t i = 0; i < METHODS; i++, m += METHOD) {
        if (m[0] && strncasecmp((const char *)m, "Zlib", METHOD) != 0 && strncasecmp((const char *)m, "None", METHOD) != 0) {
            return "is packed with something other than Zlib (Oodle?)";
        }
    }
    const uint64_t at = le64(h + 25), n = le64(h + 33);
    if (at > size || n > size - at || n < 8u || n > 64u << 20) {
        return "is cut off or damaged (its index)";
    }
    if (!sha1_is(f, at, n, h + 41)) {
        return "is damaged (its index has another sum)";
    }
    if (version >= 10u) { /* the index has two more, each with a sum of its own */
        uint8_t i4[4];
        if (!get(f, at, i4, 4)) {
            return "cannot be read";
        }
        const int32_t len = (int32_t)le32(i4); /* the mount point; below 0: two bytes a letter */
        const uint64_t skip = 4u + (len < 0 ? (uint64_t)(-(int64_t)len) * 2u : (uint64_t)len) + 4u + 8u;
        uint8_t t[2 * (4 + 8 + 8 + 20)];
        if (skip > n || n - skip < 4u || !get(f, at + skip, t, n - skip < sizeof(t) ? n - skip : sizeof(t))) {
            return "is damaged (its index)";
        }
        const uint64_t left = n - skip;
        uint32_t o = 0;
        for (uint32_t k = 0; k < 2u; k++) {
            if (o + 4u > left) {
                return "is damaged (its index)";
            }
            const bool has = le32(t + o) != 0;
            o += 4u;
            if (!has) {
                continue;
            }
            if (o + 36u > left) {
                return "is damaged (its index)";
            }
            const uint64_t a = le64(t + o), l = le64(t + o + 8u);
            if (a > size || l > size - a || !sha1_is(f, a, l, t + o + 16u)) {
                return "is damaged (a part of its index)";
            }
            o += 36u;
        }
    }
    return NULL;
}

/* A .utoc and its .ucas. *id: the container's number. */
static const char *toc_check(FsFile *f, uint64_t size, uint64_t ucas, uint64_t *id)
{
    enum { HEAD = 144, BLOCK = 12, METHOD = 32 };
    uint8_t h[HEAD];
    if (size < HEAD || !get(f, 0, h, HEAD) || memcmp(h, "-==--==--==--==-", 16) != 0) {
        return "is not a .utoc";
    }
    const uint32_t head = le32(h + 20), entries = le32(h + 24), blocks = le32(h + 28), block = le32(h + 32), methods = le32(h + 36), method = le32(h + 40), dir = le32(h + 48),
                   parts = le32(h + 52);
    if (h[16] != 2u && h[16] != 3u) {
        return "is a .utoc of another version (2 and 3 go: Unreal Engine 4.25 to 4.27)";
    }
    if (head != HEAD || block != BLOCK || (methods && method != METHOD) || methods > 16u) {
        return "is damaged (its head)";
    }
    if (h[16] == 3u && parts != 1u) {
        return "has its .ucas in several parts";
    }
    static const uint8_t none[16];
    if ((h[80] & 2u) && memcmp(h + 64, none, sizeof(none)) != 0) { /* without a key of its own it is the game's, and the engine has that */
        return "is encrypted";
    }
    if (h[80] & 4u) {
        return "is signed";
    }
    const uint64_t at = HEAD + (uint64_t)entries * (12u + 10u), names = at + (uint64_t)blocks * BLOCK;
    if (names + (uint64_t)methods * METHOD + dir + (uint64_t)entries * 33u > size) {
        return "is cut off";
    }
    for (uint32_t i = 0; i < methods; i++) {
        char m[METHOD + 1] = "";
        if (!get(f, names + i * METHOD, m, METHOD)) {
            return "cannot be read";
        }
        if (strcasecmp(m, "Zlib") != 0 && strcasecmp(m, "None") != 0) {
            return "is packed with something other than Zlib (Oodle?)";
        }
    }
    const uint32_t most = BUF / BLOCK;
    for (uint32_t i = 0; i < blocks; i += most) {
        const uint32_t n = blocks - i < most ? blocks - i : most;
        if (!get(f, at + (uint64_t)i * BLOCK, g_buf, (uint64_t)n * BLOCK)) {
            return "cannot be read";
        }
        for (uint32_t k = 0; k < n; k++) {
            const uint8_t *b = g_buf + k * BLOCK;
            const uint64_t from = le32(b) | (uint64_t)b[4] << 32, len = (uint32_t)b[5] | (uint32_t)b[6] << 8 | (uint32_t)b[7] << 16;
            if (from + len > ucas) {
                return "wants more than its .ucas has: that one is cut off";
            }
            if (b[11] > methods) {
                return "is damaged (a block)";
            }
        }
    }
    *id = le64(h + 56);
    return NULL;
}

/* --- two mods with the same package --------------------------------------- */

typedef struct {
    uint32_t utoc, ucas, win; /* their numbers in g_file; the higher the more it wins */
} Pair;
static Pair g_pair[O2N_MODS_FILES]; /* beside g_id */
#define ZEROS 4096u
static O2nModZero *g_zero;
static uint32_t g_zeros;

static bool get_of(void *file, uint64_t at, void *to, uint64_t n)
{
    return get(file, at, to, n);
}

/* After every mod has been looked at (modorder.h). */
static void upper_wins(void)
{
    ModOrderArchive *const a = g_ids > 1u ? calloc(g_ids, sizeof(*a)) : NULL;
    if (!a) {
        return;
    }
    uint32_t n = 0, packages = 0;
    for (uint32_t done = 0, below = UINT32_MAX; done < g_ids; done++) {
        uint32_t best = g_ids;
        for (uint32_t i = 0; i < g_ids; i++) {
            best = g_pair[i].win < below && (best == g_ids || g_pair[i].win > g_pair[best].win) ? i : best;
        }
        if (best == g_ids) {
            break;
        }
        below = g_pair[best].win;
        a[n] = (ModOrderArchive){.toc = &g_file[g_pair[best].utoc].file, .cas = &g_file[g_pair[best].ucas].file, .file = g_pair[best].ucas};
        n += modorder_open(&a[n], get_of);
    }
    ModOrderZero *const z = malloc(ZEROS * sizeof(*z));
    const uint32_t made = z ? modorder_zeros(a, n, z, ZEROS, &packages) : 0u;
    g_zero = made && made <= ZEROS ? malloc(made * sizeof(*g_zero)) : NULL;
    /* by file and place: each archive's come in the order of its list, which is the order of their places, but for a list whose blocks lie otherwise */
    for (uint32_t i = 0; g_zero && i < made; i++) {
        uint32_t k = g_zeros++;
        for (; k && (g_zero[k - 1u].file > z[i].file || (g_zero[k - 1u].file == z[i].file && g_zero[k - 1u].at > z[i].at)); k--) {
            g_zero[k] = g_zero[k - 1u];
        }
        g_zero[k] = (O2nModZero){z[i].file, z[i].n, z[i].at};
    }
    if (made) {
        O2N_HEAD("mods: %u things are in more than one mod: %s", packages, g_zero ? "the upper one's count" : "too many to put in order");
    }
    for (uint32_t i = 0; i < n; i++) {
        modorder_close(&a[i]);
    }
    free(z);
    free(a);
}

const O2nModZero *o2n_mods_zeros(uint32_t *n)
{
    *n = g_files ? g_zeros : 0u;
    return g_zero;
}

/* --- one mod -------------------------------------------------------------- */

static bool wrong(Mod *m, const char *file, const char *what)
{
    snprintf(m->why, sizeof(m->why), "%.*s %s", 48, file, what);
    return false;
}

/* Opens a file of the card ("/switch/...") as the next of g_file; the path in the RomFS comes later. */
static File *file_open(Mod *m, const char *card, const char *name)
{
    if (g_files >= O2N_MODS_FILES) {
        wrong(m, name, "is one file too many for all mods together");
        return NULL;
    }
    static char path[FS_MAX_PATH]; /* the call sends all of it */
    memset(path, 0, sizeof(path));
    snprintf(path, sizeof(path), "%s", card);
    File *const f = &g_file[g_files];
    memset(f, 0, sizeof(*f));
    s64 size = 0;
    FsFileSystem *const sd = fsdevGetDeviceFileSystem("sdmc");
    if (!sd || R_FAILED(fsFsOpenFile(sd, path, FsOpenMode_Read, &f->file))) {
        wrong(m, name, "cannot be opened");
        return NULL;
    }
    g_files++;
    if (R_FAILED(fsFileGetSize(&f->file, &size)) || size < 0) {
        wrong(m, name, "cannot be read");
        return NULL;
    }
    f->size = (uint64_t)size;
    return f;
}

static void files_back_to(uint32_t n)
{
    while (g_files > n) {
        File *const f = &g_file[--g_files];
        fsFileClose(&f->file);
        free(f->path);
        f->path = NULL;
    }
}

/* What the engine makes of a name: .._P.pak goes before the game's, .._3_P.pak before that. */
static uint32_t patch_number(const char *base)
{
    const size_t n = strlen(base);
    if (n < 2u || strcmp(base + n - 2u, "_P") != 0) {
        return 0;
    }
    size_t i = n - 2u;
    uint32_t v = 0, unit = 1, digits = 0;
    while (i && base[i - 1u] >= '0' && base[i - 1u] <= '9' && digits < 9u) {
        v += (uint32_t)(base[--i] - '0') * unit;
        unit *= 10u;
        digits++;
    }
    return digits && i && base[i - 1u] == '_' && v ? v + 1u : 1u;
}

static int by_order(const void *a, const void *b)
{
    const char *const x = ((const Found *)a)->name, *const y = ((const Found *)b)->name;
    const uint32_t p = patch_number(x), q = patch_number(y);
    return p != q ? (p < q ? -1 : 1) : strcasecmp(x, y);
}

/* The .utoc or .ucas of an archive in g_found, or NULL. */
static const Found *beside(const char *base, const char *ext)
{
    for (uint32_t i = 0; i < g_nfound; i++) {
        const size_t n = strlen(base);
        if (strncasecmp(g_found[i].name, base, n) == 0 && strcasecmp(g_found[i].name + n, ext) == 0) {
            return &g_found[i];
        }
    }
    return NULL;
}

/* The archives of g_found into g_file. place: the mod's own, the higher the more it wins; the engine adds up 100 times the number before _P. */
static bool archives(Mod *m, uint32_t mod, uint32_t place)
{
    static Found pak[O2N_MODS_FILES / 2u];
    uint32_t n = 0;
    for (uint32_t i = 0; i < g_nfound; i++) {
        char base[256];
        o2n_strlcpy(base, g_found[i].name, sizeof(base));
        char *const dot = strrchr(base, '.');
        *dot = 0;
        if (strcasecmp(dot + 1, "pak") != 0) {
            if (!beside(base, ".pak")) {
                return wrong(m, g_found[i].name, "has no .pak of that name");
            }
            if (!beside(base, strcasecmp(dot + 1, "utoc") == 0 ? ".ucas" : ".utoc")) {
                return wrong(m, g_found[i].name, "is without its .utoc or .ucas");
            }
            continue;
        }
        if (n >= sizeof(pak) / sizeof(pak[0])) {
            return wrong(m, g_found[i].name, "is one archive too many");
        }
        pak[n] = g_found[i];
        o2n_strlcpy(pak[n++].name, base, sizeof(pak[0].name));
    }
    qsort(pak, n, sizeof(pak[0]), by_order);
    for (uint32_t i = 0; i < n; i++) {
        static const char *const k_ext[3] = {".pak", ".utoc", ".ucas"};
        File *f[3] = {NULL, NULL, NULL};
        char name[3][300];
        for (uint32_t k = 0; k < 3u; k++) {
            const Found *const b = k ? beside(pak[i].name, k_ext[k]) : &pak[i];
            snprintf(name[k], sizeof(name[k]), "%s%s", pak[i].name, k_ext[k]);
            if (!b) {
                continue;
            }
            char path[O2N_ROMFS_PATH_MAX];
            f[k] = file_open(m, b->card, name[k]);
            if (!f[k]) {
                return false;
            }
            snprintf(path, sizeof(path), PAKS "mod%u-%u_%u_P%s", mod, i, place * 256u + i + 1u, k_ext[k]);
            f[k]->path = strdup(path);
            if (!f[k]->path) {
                return wrong(m, name[k], "has no memory left");
            }
        }
        const char *bad = pak_check(&f[0]->file, f[0]->size);
        if (bad) {
            return wrong(m, name[0], bad);
        }
        if (f[1]) {
            uint64_t id;
            bad = toc_check(&f[1]->file, f[1]->size, f[2]->size, &id);
            if (bad) {
                return wrong(m, name[1], bad);
            }
            for (uint32_t k = 0; k < g_ids; k++) {
                if (g_id[k] == id) { /* the engine keeps one container of a number and drops the other's packages */
                    return wrong(m, name[1], "has the number of an archive that is loaded already");
                }
            }
            g_pair[g_ids] = (Pair){(uint32_t)(f[1] - g_file), (uint32_t)(f[2] - g_file), place * 256u + i + 1u};
            g_id[g_ids++] = id;
        }
    }
    return true;
}

static bool is_archive(const char *name)
{
    return ends(name, ".pak") || ends(name, ".utoc") || ends(name, ".ucas");
}

static bool found_add(Mod *m, const char *card, const char *name)
{
    if (g_nfound >= O2N_MODS_FILES) {
        return wrong(m, name, "is one file too many");
    }
    for (uint32_t i = 0; i < g_nfound; i++) {
        if (strcasecmp(g_found[i].name, name) == 0) {
            return wrong(m, name, "is there twice");
        }
    }
    o2n_strlcpy(g_found[g_nfound].name, name, sizeof(g_found[0].name));
    o2n_strlcpy(g_found[g_nfound++].card, card, sizeof(g_found[0].card));
    return true;
}

/* paks/ (rel NULL), or everything under romfs/ (rel: the path in the RomFS so far, "" at its top). card is the folder without the device, and work space: names are put behind it and taken off again. */
static bool folder(Mod *m, char *card, char *rel, int depth)
{
    const size_t cn = strlen(card), rn = rel ? strlen(rel) : 0;
    char dev[FS_MAX_PATH + 8];
    snprintf(dev, sizeof(dev), "sdmc:%s", card);
    DIR *const d = opendir(dev);
    if (!d) {
        return true; /* it has none */
    }
    bool ok = true;
    struct dirent *e;
    while (ok && (e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') {
            continue;
        }
        const size_t n = strlen(e->d_name);
        if (cn + 1u + n + 1u > FS_MAX_PATH || rn + 1u + n + 1u > O2N_ROMFS_PATH_MAX || n > 250u) {
            ok = wrong(m, e->d_name, "has too long a path");
            break;
        }
        snprintf(card + cn, FS_MAX_PATH - cn, "/%s", e->d_name);
        const bool dir = e->d_type == DT_DIR;
        if (!rel) {
            ok = dir || !is_archive(e->d_name) || found_add(m, card, e->d_name);
        } else {
            snprintf(rel + rn, O2N_ROMFS_PATH_MAX - rn, "%s%s", rn ? "/" : "", e->d_name);
            const bool paks = strncasecmp(rel, PAKS, sizeof(PAKS) - 1u) == 0;
            if (dir) {
                ok = depth < DEPTH ? folder(m, card, rel, depth + 1) : wrong(m, e->d_name, "lies too deep");
            } else if (paks && (strncasecmp(e->d_name, "pakchunk0-Sage_P.", 17) == 0 || strncasecmp(e->d_name, "global.", 7) == 0 ||
                                (strncasecmp(e->d_name, "pakchunk", 8) == 0 && strncasecmp(e->d_name + 9, "-Sage.", 6) == 0))) {
                O2N_HEAD("mods: %s: %s is an archive of the game's or the port's own; it is not replaced", m->id, e->d_name);
            } else if (paks && is_archive(e->d_name)) {
                ok = found_add(m, card, e->d_name); /* as mods for the PC lie, in ~mods too */
            } else {
                File *const f = file_open(m, card, e->d_name);
                ok = f != NULL;
                if (f && !(f->path = strdup(rel))) {
                    ok = wrong(m, e->d_name, "has no memory left");
                }
            }
            rel[rn] = 0;
        }
        card[cn] = 0;
    }
    card[cn] = 0;
    closedir(d);
    return ok;
}

/* mod.ini: name and version, and of which mod it is a part; the folder's name without it. */
static void about(Mod *m)
{
    clean(m->name, sizeof(m->name), m->id);
    char path[O2N_PATH_MAX + ID_LEN + 16], line[256];
    snprintf(path, sizeof(path), "%s/mods/%s/mod.ini", g_dir, m->id);
    FILE *const f = fopen(path, "r");
    if (!f) {
        return;
    }
    size_t left = 4096;
    while (fgets(line, sizeof(line), f) && strlen(line) <= left) {
        left -= strlen(line);
        char *k = line, *v = strchr(line, '=');
        if (strncmp(k, "\xEF\xBB\xBF", 3) == 0) { /* Notepad's mark at a file's start */
            k += 3;
        }
        k += strspn(k, " \t");
        if (!v || *k == '#') {
            continue;
        }
        size_t n = (size_t)(v - k);
        while (n && (k[n - 1u] == ' ' || k[n - 1u] == '\t')) {
            n--;
        }
        v += 1u + strspn(v + 1, " \t");
        v[strcspn(v, "\r\n")] = 0;
        char s[sizeof(m->name)];
        if (n == 4u && strncmp(k, "name", 4) == 0 && clean(s, sizeof(s), v)) {
            o2n_strlcpy(m->name, s, sizeof(m->name));
        } else if (n == 7u && strncmp(k, "version", 7) == 0) {
            clean(m->version, sizeof(m->version), v);
        } else if (n == 2u && strncmp(k, "of", 2) == 0) {
            clean(m->of, sizeof(m->of), v);
        }
    }
    fclose(f);
}

/* --- the list ------------------------------------------------------------- */

static Mod *mod_of(const char *id)
{
    for (uint32_t i = 0; i < g_mods; i++) {
        if (strcasecmp(g_mod[i].id, id) == 0) {
            return &g_mod[i];
        }
    }
    return NULL;
}

static bool mod_folder(const char *id)
{
    char path[O2N_PATH_MAX + ID_LEN + 8];
    struct stat st;
    snprintf(path, sizeof(path), "%s/mods/%s", g_dir, id);
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static void mod_add(const char *id, bool on)
{
    if (g_mods >= O2N_MODS_MAX) {
        O2N_HEAD("mods: %s is left out: more than %u", id, O2N_MODS_MAX);
        return;
    }
    Mod *const m = &g_mod[g_mods++];
    memset(m, 0, sizeof(*m));
    o2n_strlcpy(m->id, id, sizeof(m->id));
    m->on = on;
    m->live = -1;
    about(m);
}

static int by_id(const void *a, const void *b)
{
    return strcasecmp(((const Mod *)a)->id, ((const Mod *)b)->id);
}

/* The folders, in the list's order; new ones on and behind it. False: none. */
static bool list(void)
{
    char path[O2N_PATH_MAX + 8], line[256];
    snprintf(path, sizeof(path), "%s/mods", g_dir);
    DIR *const d = opendir(path);
    if (!d) {
        return false;
    }
    FILE *f = fopen(g_list, "r");
    f = f ? f : fopen(g_list_new, "r"); /* the console went off between save's last two steps */
    while (f && fgets(line, sizeof(line), f)) {
        char *s = line;
        if (strncmp(s, "\xEF\xBB\xBF", 3) == 0) {
            s += 3;
        }
        s += strspn(s, " \t");
        const bool on = strncmp(s, "on ", 3) == 0, off = strncmp(s, "off ", 4) == 0;
        if (!on && !off) {
            continue;
        }
        s += on ? 3 : 4;
        s += strspn(s, " \t");
        size_t n = strcspn(s, "\r\n");
        while (n && (s[n - 1u] == ' ' || s[n - 1u] == '\t')) {
            n--;
        }
        s[n] = 0;
        if (n && n < ID_LEN && s[0] != '.' && !strpbrk(s, "/\\:") && !mod_of(s) && mod_folder(s)) {
            mod_add(s, on);
        }
    }
    if (f) {
        fclose(f);
    }
    const uint32_t known = g_mods;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.' || e->d_type != DT_DIR || mod_of(e->d_name)) {
            continue;
        }
        if (strlen(e->d_name) >= ID_LEN) {
            O2N_HEAD("mods: a folder is left out, its name is longer than %u: %.60s...", ID_LEN - 1u, e->d_name);
            continue;
        }
        mod_add(e->d_name, true);
    }
    closedir(d);
    qsort(g_mod + known, g_mods - known, sizeof(g_mod[0]), by_id);
    return g_mods != 0;
}

/* What the computer's window lays down from one page ends in one number ("... gb625953"). */
static const char *number(const char *id)
{
    const char *const s = strrchr(id, ' ');
    return s && strncmp(s, " gb", 3) == 0 ? s : "";
}

/* After every change of the order. */
static void parts(void)
{
    for (uint32_t i = 0; i < g_mods; i++) {
        g_whole[i] = -1;
        for (uint32_t k = 0; g_mod[i].of[0] && g_whole[i] < 0 && k < g_mods; k++) {
            if (!g_mod[k].of[0] && strcasecmp(g_mod[k].name, g_mod[i].of) == 0 && strcasecmp(number(g_mod[k].id), number(g_mod[i].id)) == 0) {
                g_whole[i] = (int32_t)k;
            }
        }
    }
}

/* A part is there only while the mod itself is on. */
static bool counts(uint32_t i)
{
    return g_mod[i].on && (g_whole[i] < 0 || g_mod[g_whole[i]].on);
}

/* The menu's thread. */
void o2n_mods_save(void)
{
    FILE *const f = fopen(g_list_new, "w");
    if (!f) {
        O2N_ERR("mods: cannot write %s", g_list_new);
        return;
    }
    fprintf(f, "# The mods, the first one wins. on or off, then the folder.\n");
    for (uint32_t i = 0; i < g_mods; i++) {
        fprintf(f, "%s %s\n", g_mod[i].on ? "on" : "off", g_mod[i].id);
    }
    const bool ok = !ferror(f);
    if (fclose(f) != 0 || !ok) {
        O2N_ERR("mods: %s could not be written: the list of before stays on the card", g_list_new);
        remove(g_list_new);
        return;
    }
    remove(g_list); /* a rename does not take the place of a file here */
    if (rename(g_list_new, g_list) != 0) {
        O2N_ERR("mods: %s could not be renamed; it is read as it is", g_list_new);
    }
    if (!g_armed) {
        remove(g_begun); /* touched in the menu: whatever was left out gets another try */
    }
}

/* --- a run ---------------------------------------------------------------- */

static void none(const char *why)
{
    files_back_to(0);
    g_ids = 0;
    for (uint32_t i = 0; i < g_mods; i++) {
        g_mod[i].live = -1;
    }
    if (why) {
        O2N_HEAD("mods: none in this run: %s", why);
    }
}

void o2n_mods_drop(const char *why)
{
    none(why);
    if (g_armed) {
        g_armed = false;
        remove(g_begun);
    }
}

const O2nModFile *o2n_mods_files(uint32_t *n)
{
    for (uint32_t i = 0; i < g_files; i++) {
        g_out[i] = (O2nModFile){g_file[i].path, g_file[i].size, g_file[i].file.s.session, g_file[i].file.s.object_id};
    }
    *n = g_files;
    return g_out;
}

static bool note(void)
{
    FILE *const f = fopen(g_begun, "w");
    if (f) {
        fprintf(f, "%016llx %u %u\n", (unsigned long long)g_set, g_fell, g_tried);
        fclose(f);
    }
    return f != NULL;
}

/* Whether this set may be tried; if so mods.start says that it is being tried. */
static bool begin(void)
{
    uint64_t h = O2N_FNV64_INIT;
    for (uint32_t i = 0; i < g_files; i++) {
        h = o2n_fnv64(h, g_file[i].path, strlen(g_file[i].path) + 1u);
        h = o2n_fnv64(h, &g_file[i].size, sizeof(g_file[i].size));
    }
    for (uint32_t i = 0; i < g_mods; i++) {
        if (g_mod[i].live >= 0) {
            h = o2n_fnv64(h, g_mod[i].id, strlen(g_mod[i].id) + 1u);
        }
    }
    unsigned long long was = 0;
    FILE *const f = fopen(g_begun, "r");
    if (f) {
        if (fscanf(f, "%llx %u %u", &was, &g_fell, &g_tried) != 3 || was != h) {
            g_fell = g_tried = 0;
        }
        fclose(f);
    }
    if (g_fell >= FALLS || g_tried >= TRIES) {
        return false;
    }
    g_set = h;
    g_tried++;
    g_armed = note();
    return true;
}

/* The game has stopped by itself. */
void o2n_mods_fell(void)
{
    if (g_armed) {
        g_fell++;
        note();
    }
}

/* What else a mod can be made of: o2n/sounds.h. */
static bool beside_archives(const Mod *m)
{
    static const char *const k[] = {"sound.txt", "objects.txt", "colours.txt", "patches.txt"};
    char path[O2N_PATH_MAX + ID_LEN + 24];
    struct stat st;
    for (uint32_t i = 0; i < sizeof(k) / sizeof(k[0]); i++) {
        snprintf(path, sizeof(path), "%s/mods/%s/%s", g_dir, m->id, k[i]);
        if (stat(path, &st) == 0) {
            return true;
        }
    }
    return false;
}

/* patches.txt: "patch = main+0x<where> 0x<what stands there> 0x<what comes there>", a line each, as in game.ini, or "own = ..." (o2n/own.h); # is a remark. They are meant for one version of the program: all of
   them are looked at first, and if one finds something else there, none of that mod's is written. Two mods may ask for the same word. */
void o2n_mods_words(uint8_t *text, uint64_t size)
{
    enum { MOST = 256 };
    static uint32_t at[MOST], to[MOST];
    for (uint32_t i = 0; i < g_mods; i++) {
        Mod *const m = &g_mod[i];
        char path[O2N_PATH_MAX + ID_LEN + 24], line[256];
        snprintf(path, sizeof(path), "%s/mods/%s/patches.txt", g_dir, m->id);
        FILE *const f = m->live >= 0 ? fopen(path, "r") : NULL;
        if (!f) {
            continue;
        }
        uint32_t n = 0, owns = 0;
        bool bad = false;
        while (!bad && fgets(line, sizeof(line), f)) {
            line[strcspn(line, "\r\n")] = 0;
            const char *s = line + strspn(line, " \t");
            unsigned long where, is, becomes;
            if (!*s || *s == '#') {
                continue;
            }
            if (strncmp(s, "own = ", 6) == 0) { /* (an old port does not know it, and leaves the mod's words alone) */
                bad = !o2n_own_ask(s + 6);
                owns += !bad;
                continue;
            }
            bad = n == MOST || sscanf(s, "patch = main+0x%lx 0x%lx 0x%lx", &where, &is, &becomes) != 3 || (where & 3u) || where + 4u > size || (is | becomes) >> 32;
            if (!bad) {
                const uint32_t now = o2n_rd32(text + where);
                bad = now != (uint32_t)is && now != (uint32_t)becomes;
                at[n] = (uint32_t)where;
                to[n++] = (uint32_t)becomes;
            }
        }
        fclose(f);
        if (bad) {
            O2N_HEAD("mods: %s: its patches.txt is for another program than this one (line: %.60s)", m->id, line);
            continue;
        }
        for (uint32_t k = 0; k < n; k++) {
            o2n_wr32(text + at[k], to[k]);
        }
        O2N_HEAD("mods: %s: %u words of the program, %u things of the port's own", m->id, n, owns);
    }
}

const char *o2n_mods_live(uint32_t place)
{
    for (uint32_t i = 0; i < g_mods; i++) {
        if (g_mod[i].live == (int32_t)place) {
            return g_mod[i].id;
        }
    }
    return NULL;
}

void o2n_mods_start(const char *dir)
{
    if (strncmp(dir, "sdmc:/", 6) != 0) {
        return;
    }
    o2n_strlcpy(g_dir, dir, sizeof(g_dir));
    snprintf(g_list, sizeof(g_list), "%s/mods.ini", dir);
    snprintf(g_list_new, sizeof(g_list_new), "%s/mods.ini.new", dir);
    snprintf(g_begun, sizeof(g_begun), "%s/mods.start", dir);
    if (!list()) {
        g_mods = 0;
        return;
    }
    parts();
    const u64 t0 = armGetSystemTick();
    g_buf = malloc(BUF);
    g_found = calloc(O2N_MODS_FILES, sizeof(*g_found));
    char *const card = malloc(FS_MAX_PATH), *const rel = malloc(O2N_ROMFS_PATH_MAX + 1u);
    int32_t place = 0;
    for (uint32_t i = 0; g_buf && g_found && card && rel && i < g_mods; i++) {
        Mod *const m = &g_mod[i];
        if (!counts(i)) {
            continue;
        }
        const uint32_t files = g_files, ids = g_ids;
        g_nfound = 0;
        snprintf(card, FS_MAX_PATH, "%s/mods/%s/paks", dir + 5, m->id);
        bool ok = folder(m, card, NULL, 0);
        if (ok) {
            snprintf(card, FS_MAX_PATH, "%s/mods/%s/romfs", dir + 5, m->id);
            rel[0] = 0;
            ok = folder(m, card, rel, 0);
        }
        ok = ok && archives(m, i, O2N_MODS_MAX - (uint32_t)place);
        if (ok && g_files == files && !beside_archives(m)) {
            snprintf(m->why, sizeof(m->why), "it has nothing in paks/ or romfs/");
            ok = false;
        }
        if (!ok) {
            files_back_to(files);
            g_ids = ids;
            m->bad = true;
            O2N_HEAD("mods: %s is left out: %s", m->id, m->why);
            continue;
        }
        m->live = place++;
    }
    upper_wins();
    free(rel);
    free(card);
    free(g_found);
    free(g_buf);
    g_found = NULL;
    g_buf = NULL;
    if (place && !begin()) {
        g_held = true;
        none("the game did not get far with this set twice in a row. Change something in the menu's page Mods, and they are tried again");
        return;
    }
    uint32_t off = 0;
    for (uint32_t i = 0; i < g_mods; i++) {
        const Mod *const m = &g_mod[i];
        off += !counts(i);
        if (m->live >= 0) {
            O2N_HEAD("mods: %d. %s%s%s (%s)", (int)m->live + 1, m->name, m->version[0] ? " " : "", m->version, m->id);
        }
    }
    O2N_HEAD("mods: %d on, %u off, %u files, looked over in %lu ms", (int)place, off, g_files, (unsigned long)(armTicksToNs(armGetSystemTick() - t0) / 1000000u));
}

void o2n_mods_tick(uint32_t frames)
{
    static u64 since;
    if (!g_armed || !frames) {
        return;
    }
    const u64 now = armGetSystemTick();
    since = since ? since : now;
    if (armTicksToNs(now - since) >= SURE_NS) {
        g_armed = false;
        remove(g_begun);
    }
}

/* --- the menu's page ------------------------------------------------------ */

/* A mod and its parts are one row there: the n-th of them. */
static uint32_t row_of(uint32_t n)
{
    uint32_t i = 0;
    while (i < g_mods && (g_whole[i] >= 0 || n--)) {
        i++;
    }
    return i;
}

static bool in_row(uint32_t k, uint32_t i)
{
    return k == i || g_whole[k] == (int32_t)i;
}

uint32_t o2n_mods_count(void)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < g_mods; i++) {
        n += g_whole[i] < 0;
    }
    return n;
}

void o2n_mods_row(uint32_t n, O2nModRow *r)
{
    const uint32_t i = row_of(n);
    const Mod *const m = &g_mod[i];
    r->name = m->name;
    r->on = m->on;
    r->bad = m->bad;
    r->held = g_held && m->on && !m->bad;
    r->pending = false;
    int32_t place = 0; /* the one each would have */
    for (uint32_t k = 0; k < g_mods; k++) {
        const bool in = counts(k) && !g_mod[k].bad;
        if (in_row(k, i) && !g_mod[k].bad && !g_held && (in ? g_mod[k].live != place : g_mod[k].live >= 0)) {
            r->pending = true;
        }
        place += in;
    }
}

void o2n_mods_switch(uint32_t n)
{
    const uint32_t i = row_of(n);
    g_mod[i].on = !g_mod[i].on;
    g_held = false;
}

bool o2n_mods_move(uint32_t n, bool up)
{
    static Mod to[O2N_MODS_MAX];
    const uint32_t all = o2n_mods_count();
    if (up ? !n : n + 1u >= all) {
        return false;
    }
    const uint32_t a = row_of(up ? n - 1u : n), b = row_of(up ? n : n + 1u); /* neighbours: they change places, each with its parts */
    uint32_t k = 0;
    for (uint32_t j = 0; j < all; j++) {
        const uint32_t s = row_of(j), now = s == a ? b : s == b ? a : s;
        for (uint32_t i = 0; i < g_mods && k < O2N_MODS_MAX; i++) {
            if (in_row(i, now)) {
                to[k++] = g_mod[i];
            }
        }
    }
    memcpy(g_mod, to, k * sizeof(to[0]));
    parts();
    g_held = false;
    return true;
}
