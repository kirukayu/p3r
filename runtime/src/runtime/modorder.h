#pragma once
/*
 * P3R fork (7.32): two mods that bring the same package. Its bytes come from the archive that goes first; what the engine has to load before it stands in every archive's own list, and there the list
 * that is read last counts, whichever that is (game.ini "Mods"). So the mark that lets a list count is taken away from a package of a mod below one that has it as well: only the upper one's is left.
 * The card's files stay as they are: the words go to the game as zeros (o2n_romfs_io_set_zeros).
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define MODORDER_MARK 0x732u
#define MODORDER_LIST (8u << 20) /* a list is a few hundred KiB at the most */

typedef bool (*ModOrderGet)(void *file, uint64_t at, void *to, uint64_t n);

typedef struct {
    void *toc, *cas;
    uint32_t file; /* the .ucas's number in the caller's list */
    /* found by modorder_open: the archive's list, whole, and where each of its blocks lies in the .ucas */
    uint8_t *list;
    uint64_t *from;
    uint32_t len, block, skip, count, ids, store;
} ModOrderArchive;

typedef struct {
    uint32_t file, n;
    uint64_t at;
} ModOrderZero;

static uint32_t mo_u32(const uint8_t *p)
{
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

static uint64_t mo_five(const uint8_t *p)
{
    return (uint64_t)p[0] << 32 | (uint64_t)p[1] << 24 | (uint64_t)p[2] << 16 | (uint64_t)p[3] << 8 | p[4];
}

static void modorder_close(ModOrderArchive *a)
{
    free(a->list);
    free(a->from);
    a->list = NULL;
    a->from = NULL;
    a->count = 0;
}

/* The list of an archive whose .utoc has been looked over. False: it has none, or one that is packed (then it was not made by the port's program and has no marks). */
static bool modorder_open(ModOrderArchive *a, ModOrderGet get)
{
    uint8_t h[144], b[1200];
    a->list = NULL;
    a->from = NULL;
    a->count = 0;
    if (!get(a->toc, 0, h, sizeof(h))) {
        return false;
    }
    const uint32_t entries = mo_u32(h + 24), blocks = mo_u32(h + 28), size = mo_u32(h + 44);
    uint32_t at = entries;
    for (uint32_t i = 0; i < entries && at == entries; i += 100u) {
        const uint32_t n = entries - i < 100u ? entries - i : 100u;
        if (!get(a->toc, 144u + 12ull * i, b, 12ull * n)) {
            return false;
        }
        for (uint32_t k = 0; k < n && at == entries; k++) {
            at = b[12u * k + 11u] == 10u ? i + k : at;
        }
    }
    if (at == entries || size < 1024u || !get(a->toc, 144u + 12ull * entries + 10ull * at, b, 10)) {
        return false;
    }
    const uint64_t off = mo_five(b), len = mo_five(b + 5), first = off / size, last = len ? (off + len - 1u) / size : first;
    if (len < 28u || len > MODORDER_LIST || last >= blocks) {
        return false;
    }
    a->len = (uint32_t)len;
    a->block = size;
    a->skip = (uint32_t)(off % size);
    a->list = malloc((size_t)len);
    a->from = malloc((size_t)(last - first + 1u) * sizeof(*a->from));
    uint32_t done = 0;
    for (uint64_t k = first; a->list && a->from && k <= last; k++) {
        if (!get(a->toc, 144u + 22ull * entries + 12u * k, b, 12)) {
            break;
        }
        const uint32_t in = k == first ? a->skip : 0u, n = len - done < size - in ? (uint32_t)(len - done) : size - in;
        const uint64_t from = mo_u32(b) | (uint64_t)b[4] << 32;
        const uint32_t whole = (uint32_t)b[8] | (uint32_t)b[9] << 8 | (uint32_t)b[10] << 16;
        if (b[11] || whole < in + n || !get(a->cas, from + in, a->list + done, n)) {
            break;
        }
        a->from[k - first] = from;
        done += n;
    }
    /* its number, how many packages; the names, their numbers, the packages' numbers: each with its length before it; then a line of 32 bytes for each */
    uint64_t o = 12;
    for (uint32_t k = 0; done == len && k < 3u; k++) {
        const uint64_t unit = k < 2u ? 1u : 8u, n = o + 4u <= len ? mo_u32(a->list + o) : len;
        a->ids = (uint32_t)(o + 4u);
        o += 4u + n * unit;
        if (o + 4u > len) {
            done = 0;
        }
    }
    const uint32_t count = done == len ? mo_u32(a->list + 8) : 0u;
    a->store = (uint32_t)(o + 4u);
    if (!count || o + 4u + 32ull * count > len || a->ids + 8ull * count + 4u != a->store) {
        modorder_close(a);
        return false;
    }
    a->count = count;
    return true;
}

/* a: the archives in the order they win, opened. out: at most cap pieces, by archive and place; how many there are is given back (more than cap: no more room, none is to be used). */
static uint32_t modorder_zeros(const ModOrderArchive *a, uint32_t n, ModOrderZero *out, uint32_t cap, uint32_t *packages)
{
    uint64_t all = 0;
    for (uint32_t i = 0; i < n; i++) {
        all += a[i].count;
    }
    uint64_t room = 64;
    while (room < 2u * all) {
        room *= 2u;
    }
    uint64_t *const seen = calloc((size_t)room, sizeof(*seen));
    uint32_t made = 0;
    *packages = 0;
    for (uint32_t i = 0; seen && i < n; i++) {
        for (uint32_t k = 0; k < a[i].count; k++) {
            uint64_t id;
            memcpy(&id, a[i].list + a[i].ids + 8u * k, 8);
            id += !id;
            uint64_t s = (id ^ id >> 32) & (room - 1u);
            while (seen[s] && seen[s] != id) {
                s = (s + 1u) & (room - 1u);
            }
            if (!seen[s]) {
                seen[s] = id;
                continue;
            }
            const uint32_t at = a[i].store + 32u * k + 20u;
            if (mo_u32(a[i].list + at) != MODORDER_MARK) {
                continue;
            }
            ++*packages;
            for (uint32_t p = at; p < at + 4u;) { /* in two pieces where a block ends in it */
                const uint32_t q = a[i].skip + p, left = a[i].block - q % a[i].block, m = left < at + 4u - p ? left : at + 4u - p;
                if (made < cap) {
                    out[made] = (ModOrderZero){a[i].file, m, a[i].from[q / a[i].block] + q % a[i].block};
                }
                made++;
                p += m;
            }
        }
    }
    free(seen);
    return made;
}
