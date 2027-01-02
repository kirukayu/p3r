/* P3R fork (7.32): the port's large files lie packed in its title. See o2n/portfs.h. */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/iosupport.h>
#include <sys/stat.h>
#include <switch.h>

#include "o2n/log.h"
#include "o2n/portfs.h"
#include "o2n/untight.h"

#define MAGIC "O2NZFIL1"
#define BLOCK_MOST (1u << 20)
#define MAPS 8u
#define PATH_ROOM 400u

typedef struct {
    char magic[8];
    uint64_t size;
    uint32_t block, blocks;
} Head; /* then blocks + 1 words: where each block begins behind them */

/* What is known of a packed file; it stays for good, whoever opens it again finds it. */
typedef struct {
    char name[64];
    Head h;
    uint32_t *at;
    uint32_t most; /* the longest block as it lies there */
} Map;

typedef struct {
    const Map *map; /* NULL: the file is not packed, and all goes to the device under this one */
    uint64_t pos;
    uint32_t have; /* the block in buf + 1 */
    uint8_t *buf, *in;
} File;
_Static_assert(sizeof(File) % 8u == 0, "the other device's own state lies behind it");
#define UNDER(f) ((void *)((uint8_t *)(f) + sizeof(File)))

static const devoptab_t *g_u;
static devoptab_t g_tab;
static char g_name[16], g_from[96]; /* what it is called; what stands before a path on the device under it */
static Map g_map[MAPS];
static Mutex g_lock;

static bool read_at(struct _reent *r, File *f, uint64_t at, void *to, size_t n)
{
    if (g_u->seek_r(r, UNDER(f), (off_t)at, SEEK_SET) != (off_t)at) {
        return false;
    }
    for (size_t done = 0; done < n;) {
        const ssize_t k = g_u->read_r(r, UNDER(f), (char *)to + done, n - done);
        if (k <= 0) {
            return false;
        }
        done += (size_t)k;
    }
    return true;
}

static const Map *map_of(struct _reent *r, File *f, const char *path)
{
    const char *name = strrchr(path, '/');
    name = name ? name + 1 : path;
    const Map *found = NULL;
    mutexLock(&g_lock);
    uint32_t i = 0;
    while (i < MAPS && g_map[i].at && strcmp(g_map[i].name, name) != 0) {
        i++;
    }
    if (i < MAPS && g_map[i].at) {
        found = &g_map[i];
    } else if (i < MAPS && strlen(name) < sizeof(g_map[i].name)) {
        Map *const m = &g_map[i];
        Head h;
        uint32_t *at = NULL;
        bool ok = read_at(r, f, 0, &h, sizeof(h)) && memcmp(h.magic, MAGIC, 8) == 0 && h.block && h.block <= BLOCK_MOST && h.size && h.blocks == (h.size + h.block - 1u) / h.block && h.blocks < 1u << 22;
        ok = ok && (at = malloc(4u * ((size_t)h.blocks + 1u))) != NULL && read_at(r, f, sizeof(h), at, 4u * ((size_t)h.blocks + 1u));
        m->most = 0;
        for (uint32_t k = 0; ok && k < h.blocks; k++) {
            ok = at[k] < at[k + 1u] && at[k + 1u] - at[k] <= h.block;
            m->most = at[k + 1u] - at[k] > m->most ? at[k + 1u] - at[k] : m->most;
        }
        if (ok) {
            strcpy(m->name, name);
            m->h = h;
            m->at = at;
            found = m;
        } else {
            free(at);
            O2N_ERR("portfs: %s is damaged", path);
        }
    }
    mutexUnlock(&g_lock);
    return found;
}

/* The same place on the device under this one: some of them find themselves by the name in the path. false: too long. */
static bool under(const char *path, const char *end, char *out, size_t room)
{
    const char *p = strchr(path, ':');
    return snprintf(out, room, "%s%s%s", g_from, p ? p + 1 : path, end) < (int)room;
}

static int z_open(struct _reent *r, void *fs, const char *path, int flags, int mode)
{
    File *const f = fs;
    char with[PATH_ROOM];
    memset(f, 0, sizeof(*f));
    if ((flags & O_ACCMODE) == O_RDONLY && under(path, ".z", with, sizeof(with)) && g_u->open_r(r, UNDER(f), with, flags, mode) >= 0) {
        f->map = map_of(r, f, with);
        f->buf = f->map ? malloc((size_t)f->map->h.block + f->map->most) : NULL;
        if (!f->buf) {
            g_u->close_r(r, UNDER(f));
            r->_errno = f->map ? ENOMEM : EIO;
            return -1;
        }
        f->in = f->buf + f->map->h.block;
        return 0;
    }
    if (!under(path, "", with, sizeof(with))) {
        r->_errno = ENAMETOOLONG;
        return -1;
    }
    return g_u->open_r(r, UNDER(f), with, flags, mode);
}

static int z_close(struct _reent *r, void *fd)
{
    File *const f = fd;
    free(f->buf);
    f->buf = NULL;
    return g_u->close_r(r, UNDER(f));
}

static uint32_t plain_of(const Map *m, uint32_t b)
{
    const uint64_t left = m->h.size - (uint64_t)b * m->h.block;
    return left < m->h.block ? (uint32_t)left : m->h.block;
}

static bool block_to(struct _reent *r, File *f, uint32_t b, uint8_t *to)
{
    const Map *const m = f->map;
    const uint32_t n = m->at[b + 1u] - m->at[b], plain = plain_of(m, b);
    const uint64_t at = sizeof(Head) + 4u * ((uint64_t)m->h.blocks + 1u) + m->at[b];
    if (n == plain) { /* one that did not get smaller lies there as it is */
        return read_at(r, f, at, to, n);
    }
    return n < plain && read_at(r, f, at, f->in, n) && n > 2u && f->in[0] == O2N_UT_MARK && o2n_untight(to, plain, f->in, n);
}

static ssize_t z_read(struct _reent *r, void *fd, char *to, size_t n)
{
    File *const f = fd;
    if (!f->map) {
        return g_u->read_r(r, UNDER(f), to, n);
    }
    const Map *const m = f->map;
    size_t done = 0;
    while (done < n && f->pos < m->h.size) {
        const uint32_t b = (uint32_t)(f->pos / m->h.block), off = (uint32_t)(f->pos % m->h.block), plain = plain_of(m, b);
        const size_t k = n - done < plain - off ? n - done : plain - off;
        bool ok = true;
        if (f->have != b + 1u && k == plain) {
            ok = block_to(r, f, b, (uint8_t *)to + done); /* all of it is wanted: straight to where it goes */
        } else {
            if (f->have != b + 1u) {
                f->have = 0;
                ok = block_to(r, f, b, f->buf);
                f->have = ok ? b + 1u : 0u;
            }
            if (ok) {
                memcpy(to + done, f->buf + off, k);
            }
        }
        if (!ok) {
            r->_errno = EIO;
            return done ? (ssize_t)done : -1;
        }
        done += k;
        f->pos += k;
    }
    return (ssize_t)done;
}

static off_t z_seek(struct _reent *r, void *fd, off_t pos, int dir)
{
    File *const f = fd;
    if (!f->map) {
        return g_u->seek_r(r, UNDER(f), pos, dir);
    }
    const int64_t to = (dir == SEEK_SET ? 0 : dir == SEEK_CUR ? (int64_t)f->pos : (int64_t)f->map->h.size) + (int64_t)pos;
    if (to < 0) {
        r->_errno = EINVAL;
        return -1;
    }
    f->pos = (uint64_t)to;
    return (off_t)to;
}

static int z_fstat(struct _reent *r, void *fd, struct stat *st)
{
    File *const f = fd;
    const int rc = g_u->fstat_r(r, UNDER(f), st);
    if (rc >= 0 && f->map) {
        st->st_size = (off_t)f->map->h.size;
    }
    return rc;
}

static int z_stat(struct _reent *r, const char *path, struct stat *st)
{
    char with[PATH_ROOM];
    if (under(path, ".z", with, sizeof(with)) && g_u->stat_r(r, with, st) >= 0) {
        File *const f = calloc(1, g_tab.structSize);
        const int rc = f ? z_open(r, f, path, O_RDONLY, 0) : -1;
        if (rc >= 0) {
            st->st_size = f->map ? (off_t)f->map->h.size : st->st_size;
            z_close(r, f);
        }
        free(f);
        return rc < 0 ? -1 : 0;
    }
    if (!under(path, "", with, sizeof(with))) {
        r->_errno = ENAMETOOLONG;
        return -1;
    }
    return g_u->stat_r(r, with, st);
}

static DIR_ITER *z_diropen(struct _reent *r, DIR_ITER *d, const char *path)
{
    char with[PATH_ROOM];
    if (!under(path, "", with, sizeof(with))) {
        r->_errno = ENAMETOOLONG;
        return NULL;
    }
    return g_u->diropen_r(r, d, with);
}

bool o2n_portfs_start(const char *from, const char *to)
{
    const char *const end = strchr(from, ':');
    if (!end || snprintf(g_name, sizeof(g_name), "%s", to) >= (int)sizeof(g_name) || snprintf(g_from, sizeof(g_from), "%s", from) >= (int)sizeof(g_from)) {
        return false;
    }
    g_u = GetDeviceOpTab(from);
    if (!g_u || strlen(g_u->name) != (size_t)(end - from) || strncmp(g_u->name, from, (size_t)(end - from)) != 0) { /* (a name with a figure behind it is found under the name without) */
        g_u = NULL;
        return false;
    }
    g_tab = *g_u; /* its folders, and what it knows the device by */
    g_tab.name = g_name;
    g_tab.structSize = sizeof(File) + g_u->structSize;
    g_tab.open_r = z_open;
    g_tab.close_r = z_close;
    g_tab.read_r = z_read;
    g_tab.seek_r = z_seek;
    g_tab.fstat_r = z_fstat;
    g_tab.stat_r = z_stat;
    g_tab.lstat_r = z_stat;
    g_tab.diropen_r = z_diropen;
    return AddDevice(&g_tab) >= 0;
}
