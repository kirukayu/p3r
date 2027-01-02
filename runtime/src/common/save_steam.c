/* P3R fork (sf581): a Steam save of Persona 3 Reload made into the console's.
 *
 * Both are Unreal's GVAS of one class. SaveDataHeadder (what the list of saves shows) is field for field the same. SaveDataArea, the
 * game's own memory, is written on Steam as one UInt32Property for every number that is not nought, its index the place, and on the
 * console as a single array of 917,888 bytes; Steam's file is locked with a fixed key besides (one that is not, as other shops or a tool leave
 * it, is taken just the same). The area holds seven pages, the save and
 * the six it can go back to, each of these with twelve numbers before it that the game lists it by; a page is a chain of blocks {id, version, bytes, data} up to 0xf0f0f0f0. One block differs, the settings:
 * 2,064 bytes on Steam (its keyboard is in there), 16 on the console ({0, the time, 0, 0}): what follows it lies 512 numbers earlier. In
 * the block of the field, where the hero stands, five places are kept as Unreal's own FTransform: the PC's has a hole of one number behind the
 * three of the place, the console's has none, so its scale begins a number earlier (left as it was, the hero comes out with no width). And
 * one mark goes: the save knows which of the fourteen add-ons it has met, the ninth is the PC's alone, and the game refuses a save that knows
 * an add-on the console has not.
 *
 * The files come from outside: nothing is read without its bounds, and whatever is not as described is refused. */
#include "o2n/save_steam.h"

#include <stdlib.h>
#include <string.h>

#define AREA 229472u /* numbers of the console's area; Steam's may lie 512 farther */
#define FAR (AREA + 512u)
#define PAGES 7u
#define ABOUT 12u /* what stands before a page to go back to: the month, the day, ..., the level, the time played */
#define END 0xF0F0F0F0u
#define LOCKED 0x0B650015u
#define FIELD 0x31u  /* the block of the field */
#define STAND 0xCD0u /* its first transform: a turn (4 numbers), a place (3), a scale (3); the next lie 16 on */
#define STANDS 5u
#define NINTH 0xA7u  /* the mark of the ninth add-on, which only the PC has */

typedef struct {
    const uint8_t *d;
    size_t n, p;
    bool bad;
} In;

typedef struct {
    const char *name, *kind;
    uint32_t name_n, kind_n, size, index;
    size_t at, data;
} Tag;

static void unlock(const uint8_t *in, uint8_t *out, size_t n)
{
    static const char key[] = "ae5zeitaix1joowooNgie3fahP5Ohph";
    for (size_t i = 0; i < n; i++) {
        const uint8_t b = in[i] ^ (uint8_t)key[i % (sizeof(key) - 1)];
        out[i] = (uint8_t)((b >> 4 & 3) | (b & 3) << 4 | (b & 0xCC));
    }
}

static void skip(In *i, size_t k)
{
    if (i->bad || i->n - i->p < k) {
        i->bad = true;
    } else {
        i->p += k;
    }
}

static uint32_t u32(In *i)
{
    uint32_t v = 0;
    const size_t at = i->p;
    skip(i, 4);
    if (!i->bad) {
        memcpy(&v, i->d + at, 4);
    }
    return v;
}

/* A string as Unreal writes it: its length with the nought, then its letters; a length below nought means two bytes a letter. */
static const char *str(In *i, uint32_t *len)
{
    const int32_t k = (int32_t)u32(i);
    const char *s = (const char *)i->d + i->p;
    *len = 0;
    skip(i, k < 0 ? (size_t)(-(int64_t)k) * 2u : (size_t)k);
    if (i->bad || k <= 0) {
        return "";
    }
    *len = (uint32_t)k - 1u;
    return s;
}

static bool is(const char *s, uint32_t n, const char *word)
{
    return n == strlen(word) && memcmp(s, word, n) == 0;
}

/* 1: an entry, read past; 0: the end of the list; -1: not as Unreal writes it. */
static int tag(In *i, Tag *t)
{
    uint32_t k;
    t->at = i->p;
    t->name = str(i, &t->name_n);
    if (i->bad) {
        return -1;
    }
    if (is(t->name, t->name_n, "None")) {
        return 0;
    }
    t->kind = str(i, &t->kind_n);
    t->size = u32(i);
    t->index = u32(i);
    if (is(t->kind, t->kind_n, "StructProperty")) {
        str(i, &k);
        skip(i, 16);
    } else if (is(t->kind, t->kind_n, "BoolProperty")) {
        skip(i, 1);
    } else if (is(t->kind, t->kind_n, "ByteProperty") || is(t->kind, t->kind_n, "EnumProperty") || is(t->kind, t->kind_n, "ArrayProperty") ||
               is(t->kind, t->kind_n, "SetProperty")) {
        str(i, &k);
    } else if (is(t->kind, t->kind_n, "MapProperty")) {
        str(i, &k);
        str(i, &k);
    }
    const size_t own = i->p;
    skip(i, 1);
    if (i->bad || i->d[own]) {
        return -1;
    }
    t->data = i->p;
    skip(i, t->size);
    return i->bad ? -1 : 1;
}

/* Past GVAS's head: the versions, then the class, which has to be the game's. */
static bool head(In *i)
{
    uint32_t n;
    if (i->n < 22 || memcmp(i->d, "GVAS", 4) != 0) {
        return false;
    }
    i->p = 22;
    str(i, &n);
    u32(i);
    n = u32(i);
    skip(i, n < 4096u ? (size_t)n * 20u : i->n);
    const char *s = str(i, &n);
    return !i->bad && (is(s, n, "/Script/xrd777.XRD777SaveGame") || is(s, n, "/Script/xrd777.AstreaSaveGame")); /* the second story has a class of its own */
}

/* The console's form, there to its end: a copy that broke off, or a full card, leaves a good start with nothing behind it. */
static bool whole(const uint8_t *d, size_t n)
{
    In i = {.d = d, .n = n};
    Tag t;
    return head(&i) && tag(&i, &t) > 0 && tag(&i, &t) > 0 && is(t.name, t.name_n, "SaveDataArea") && is(t.kind, t.kind_n, "ArrayProperty") &&
           tag(&i, &t) == 0;
}

/* A file's start laid open: past its head, or not a save of the game. */
static O2nSaveKind look(const uint8_t *d, const size_t all, uint8_t b[O2N_SAVE_LOOK], In *i)
{
    uint32_t magic;
    size_t n = all;
    n = n < O2N_SAVE_LOOK ? n : O2N_SAVE_LOOK;
    if (n < 64) {
        return O2N_SAVE_NONE;
    }
    memcpy(&magic, d, 4);
    if (magic == LOCKED) {
        unlock(d, b, n);
    } else {
        memcpy(b, d, n);
    }
    *i = (In){.d = b, .n = n};
    if (!head(i)) {
        return O2N_SAVE_NONE;
    }
    In j = *i;
    Tag t;
    const bool numbers = tag(&j, &t) > 0 && tag(&j, &t) > 0 && is(t.name, t.name_n, "SaveDataArea") && is(t.kind, t.kind_n, "UInt32Property");
    return magic == LOCKED || numbers ? O2N_SAVE_STEAM : whole(d, all) ? O2N_SAVE_CONSOLE : O2N_SAVE_NONE;
}

O2nSaveKind o2n_save_kind(const uint8_t *d, size_t n)
{
    uint8_t b[O2N_SAVE_LOOK];
    In i;
    return look(d, n, b, &i);
}

bool o2n_save_head(const uint8_t *d, size_t n, O2nSaveHead *h)
{
    static const char *const word[] = {"Month", "Day", "PlayerLevel", "PlayTime"};
    uint32_t *const at[] = {&h->month, &h->day, &h->level, &h->played};
    uint8_t b[O2N_SAVE_LOOK];
    In i;
    Tag t;
    *h = (O2nSaveHead){0};
    if (look(d, n, b, &i) == O2N_SAVE_NONE || tag(&i, &t) <= 0 || !is(t.name, t.name_n, "SaveDataHeadder")) {
        return false;
    }
    In j = {.d = b + t.data, .n = t.size};
    while (tag(&j, &t) > 0) {
        for (uint32_t k = 0; k < 4u; k++) {
            if (is(t.name, t.name_n, word[k]) && t.size == 4u) {
                memcpy(at[k], j.d + t.data, 4);
            }
        }
        if (is(t.name, t.name_n, "SaveSlotName")) {
            In s = {.d = j.d + t.data, .n = t.size};
            uint32_t len;
            const char *name = str(&s, &len);
            for (uint32_t k = 8; len < 13u && k < len && name[k] >= '0' && name[k] <= '9'; k++) {
                h->slot = h->slot * 10u + (uint32_t)(name[k] - '0');
            }
        }
    }
    h->played /= 30u;
    return h->slot != 0;
}

/* One page from Steam's numbers (w) into the console's (o). */
static bool page(const uint32_t *w, uint32_t *o, uint32_t k, uint32_t when)
{
    const uint32_t from = k ? 32784u * k - 4u : 0u, to = k + 1u < PAGES ? 32784u * (k + 1u) - 4u : AREA, own = k + 1u;
    uint32_t p = from + 1u, q = p;
    if (w[p] != own << 16 || w[p + 1] != 1u || w[p + 2] != 0x180u) {
        return k != 0; /* never written; the save itself has to be there */
    }
    if (k) {
        memcpy(o + from - ABOUT, w + from - ABOUT, ABOUT * 4u);
    }
    o[from] = w[from];
    for (uint32_t blocks = 0; blocks < 200u && p < FAR - 3u; blocks++) {
        if (w[p] == END) {
            if (q >= to) {
                return false;
            }
            o[q] = END;
            return true;
        }
        const uint32_t id = w[p] & 0xFFFFu, size = w[p + 2], words = (size + 3u) / 4u;
        const bool settings = id == 0x200u;
        const uint32_t takes = settings ? 4u : words;
        if (w[p] >> 16 != own || size > 0x10000u || words > FAR - 3u - p || takes + 3u > to - q || id == 0x201u ||
            (settings && (w[p + 1] != 1u || size != 0x810u))) {
            return false;
        }
        if (settings) {
            const uint32_t s[7] = {own << 16 | 0x201u, 1u, 0x10u, 0, when, 0, 0};
            memcpy(o + q, s, sizeof(s));
        } else {
            memcpy(o + q, w + p, (size_t)(words + 3u) * 4u);
            if (id == 5u && words > NINTH / 32u) {
                o[q + 3u + NINTH / 32u] &= ~(1u << NINTH % 32u);
            }
            for (uint32_t s = 0; id == FIELD && s < STANDS && STAND + 16u * s + 11u < words; s++) {
                uint32_t *const x = o + q + 3u + STAND + 16u * s;
                memmove(x + 7, x + 8, 3u * 4u);
                x[10] = 0;
            }
        }
        p += words + 3u;
        q += takes + 3u;
    }
    return false;
}

static uint8_t *put(uint8_t *o, const void *p, size_t n)
{
    memcpy(o, p, n);
    return o + n;
}

static uint8_t *put_str(uint8_t *o, const char *s)
{
    const uint32_t n = (uint32_t)strlen(s) + 1u;
    return put(put(o, &n, 4), s, n);
}

uint8_t *o2n_save_from_steam(const uint8_t *file, size_t n, uint32_t when, size_t *out_n, const char **why)
{
    *why = "not a Steam save of the game";
    if (n > O2N_SAVE_MAX || o2n_save_kind(file, n) != O2N_SAVE_STEAM) {
        return NULL;
    }
    uint8_t *d = malloc(n), *out = NULL;
    uint32_t *w = calloc(FAR, 4), *o = calloc(AREA, 4);
    if (!d || !w || !o) {
        *why = "no memory";
        goto done;
    }
    if (memcmp(file, "GVAS", 4) == 0) {
        memcpy(d, file, n);
    } else {
        unlock(file, d, n);
    }
    In i = {.d = d, .n = n};
    size_t area = 0, end = 0;
    bool first = false;
    uint32_t played = 0;
    Tag t;
    int r = head(&i) ? 1 : -1;
    while (r > 0 && (r = tag(&i, &t)) > 0) {
        if (is(t.name, t.name_n, "SaveDataArea")) {
            if (!is(t.kind, t.kind_n, "UInt32Property") || t.size != 4u || t.index >= FAR) {
                r = -1;
                break;
            }
            area = area ? area : t.at;
            memcpy(&w[t.index], d + t.data, 4);
        } else if (is(t.name, t.name_n, "SaveDataHeadder") && !area && !first) {
            In j = {.d = d + t.data, .n = t.size};
            Tag u;
            while (tag(&j, &u) > 0) {
                if (is(u.name, u.name_n, "PlayTime") && u.size == 4u) {
                    memcpy(&played, j.d + u.data, 4);
                }
            }
            first = true;
        } else {
            r = -1;
        }
    }
    end = t.at;
    *why = "cut short, or of a version the port does not know";
    if (r != 0 || !area || !first) {
        goto done;
    }
    for (uint32_t k = 0; k < PAGES; k++) {
        if (!page(w, o, k, when ? when : 1700000000u + played / 30u)) { /* the same file gives the same bytes, a later one a later time */
            goto done;
        }
    }
    const uint32_t bytes = AREA * 4u, with = bytes + 4u, index = 0;
    const size_t size = area + 4 + 13 + 4 + 14 + 8 + 4 + 13 + 1 + 4 + bytes + (n - end);
    out = malloc(size);
    if (!out) {
        *why = "no memory";
        goto done;
    }
    uint8_t *x = put(out, d, area);
    x = put_str(x, "SaveDataArea");
    x = put_str(x, "ArrayProperty");
    x = put(put(x, &with, 4), &index, 4);
    x = put_str(x, "ByteProperty");
    *x++ = 0;
    x = put(put(x, &bytes, 4), o, bytes);
    x = put(x, d + end, n - end);
    *out_n = (size_t)(x - out);
    *why = "";
done:
    free(o);
    free(w);
    free(d);
    return out;
}

bool o2n_save_rename(uint8_t *d, size_t n, const char *to)
{
    In i = {.d = d, .n = n};
    const uint32_t want = (uint32_t)strlen(to);
    if (!head(&i)) {
        return false;
    }
    const size_t last = i.n - i.p > 4096u ? i.p + 4096u : i.n;
    for (size_t p = i.p; last > p && last - p > want + 5u; p++) {
        uint32_t len;
        memcpy(&len, d + p, 4);
        if (len == want + 1u && memcmp(d + p + 4, "SaveData", 8) == 0 && d[p + 12] >= '0' && d[p + 12] <= '9' && d[p + 4 + want] == 0) {
            memcpy(d + p + 4, to, want);
            return true;
        }
    }
    return false;
}
