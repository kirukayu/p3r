/* P3R fork (7.32): changes to the game's own things. See o2n/objects.h. The game's threads: no libc, no file, no log. */
#include "o2n/objects.h"

#include "o2n/util.h"

/* Unreal Engine 4.27, a program without an editor. A thing: */
#define OB_FLAGS 0x08u  /* 0x1000: it has been read, and is not ready yet */
#define OB_CLASS 0x10u
#define OB_NAME 0x18u   /* the name's number, then the number behind the name */
#define OB_OUTER 0x20u
/* a type (a class is one): */
#define TY_SUPER 0x40u
#define TY_FIELDS 0x50u
#define TY_SIZE 0x58u
#define TY_BEGIN 0x2B8u /* among its functions: new ones of it are made (UStruct::InitializeStruct) */
/* a field: */
#define FI_CLASS 0x08u  /* its kind: the name, and at 0x10 what it can be taken for */
#define FI_NEXT 0x20u
#define FI_NAME 0x28u
#define FI_COUNT 0x34u  /* a fixed row of so many */
#define FI_SIZE 0x38u
#define FI_AT 0x4Cu
#define FI_OF 0x78u     /* what is in it: a struct's type, a list's one, a map's key, an enumeration's number, four bytes of a switch */
#define FI_OF2 0x80u    /* a map's value, an enumeration */
#define FI_LAYOUT 0x88u /* a map: where the value is in a pair, the next of a bucket, its bucket, the size of all */
/* a model made of bones: the list of its materials, one is so long and begins with the material */
#define MO_SLOTS 0xD8u
#define MO_SLOT 0x28u
/* a table: */
#define TA_TYPE 0x28u
#define TA_ROWS 0x30u
/* an enumeration: */
#define EN_NAMES 0x40u

enum { /* what a field can be taken for */
    IS_BYTE = 1u << 6,
    IS_FLOAT = 1u << 8,
    IS_NAME = 1u << 13,
    IS_STR = 1u << 14,
    IS_THING = 1u << 16,
    IS_BOOL = 1u << 17,
    IS_STRUCT = 1u << 20,
    IS_LIST = 1u << 21,
    IS_NUMBER = 1u << 24,
    IS_SOFT = 1u << 29
};
#define IS_DOUBLE (1ull << 32)
#define IS_MAP (1ull << 46)
#define IS_ENUM (1ull << 48)

typedef void (*Loaded)(uint8_t *thing);
typedef void (*Name)(uint32_t to[2], const uint16_t *s, int32_t find);
typedef void *(*Mem)(void *p, uint64_t n, uint32_t align);
typedef uint8_t *(*Make)(const uint8_t *class, uint8_t *in);
static Make g_make;
static Loaded g_loaded;
static Name g_name;
static Mem g_mem;
static const uint8_t *g_names;
static O2nObjThing *g_t;
static const O2nObjLine *g_l;
static uint32_t g_things, g_lines;
static const O2nRomfsHandle *g_file; /* scripts.bin of the mods */
static uint32_t g_files;
static uint16_t g_slot[1024]; /* things by their names' numbers, from 1 */
static uint32_t g_state;      /* 0 nothing, 1 the names are being asked for, 2 ready */
/* for the log */
volatile uint32_t g_o2n_ob_slots; /* places of models that had no material */
static uint32_t g_model;
volatile uint32_t g_o2n_ob_done, g_o2n_ob_made, g_o2n_ob_lost, g_o2n_ob_seen, g_o2n_ob_line;

static uint32_t rd32(const uint8_t *p)
{
    return *(const uint32_t *)(const void *)p;
}

static uint8_t *rdp(const uint8_t *p)
{
    return *(uint8_t *const *)(const void *)p;
}

static void wr32(uint8_t *p, uint32_t v)
{
    *(uint32_t *)(void *)p = v;
}

static void wrp(uint8_t *p, const void *v)
{
    *(const void **)(void *)p = v;
}

static uint32_t low(uint32_t c)
{
    return c - 'A' < 26u ? c | 32u : c;
}

/* --- names ---------------------------------------------------------------- */

/* The letters of a name; *wide: two bytes each. */
static const uint8_t *letters(uint32_t id, uint32_t *n, bool *wide)
{
    const uint8_t *const b = rdp(g_names + 0x28u + 8u * (id >> 16));
    if (!b) {
        *n = 0;
        return NULL;
    }
    const uint8_t *const e = b + 2u * (id & 0xFFFFu);
    const uint32_t h = *(const uint16_t *)(const void *)e;
    *n = h >> 6;
    *wide = h & 1u;
    return e + 2;
}

/* The name is this one, letters large or small. */
static bool is(uint32_t id, const char *s, uint32_t n)
{
    uint32_t k;
    bool wide;
    const uint8_t *const l = letters(id, &k, &wide);
    if (!l || k != n) {
        return false;
    }
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t c = wide ? ((const uint16_t *)(const void *)l)[i] : l[i];
        if (low(c) != low((uint8_t)s[i])) {
            return false;
        }
    }
    return true;
}

/* UTF-8 to the game's letters; how many, without the end. */
static uint32_t wide_of(uint16_t *to, uint32_t cap, const char *s, uint32_t n)
{
    uint32_t k = 0;
    for (uint32_t i = 0; i < n && k + 2u < cap;) {
        uint32_t c = (uint8_t)s[i++];
        const uint32_t more = c >= 0xF0u ? 3u : c >= 0xE0u ? 2u : c >= 0xC0u ? 1u : 0u;
        c = more == 3u ? c & 7u : more == 2u ? c & 15u : more ? c & 31u : c;
        for (uint32_t m = 0; m < more && i < n; m++) {
            c = c << 6 | ((uint8_t)s[i++] & 63u);
        }
        if (c >= 0x10000u) {
            to[k++] = (uint16_t)(0xD7C0u + (c >> 10));
            c = 0xDC00u | (c & 0x3FFu);
        }
        to[k++] = (uint16_t)c;
    }
    to[k] = 0;
    return k;
}

#define LETTERS 512u
static void name_of(uint32_t to[2], const char *s, uint32_t n)
{
    uint16_t w[LETTERS];
    wide_of(w, LETTERS, s, n);
    to[0] = to[1] = 0;
    if (w[0]) {
        g_name(to, w, 1);
    }
}

static uint32_t len(const char *s)
{
    uint32_t n = 0;
    while (s[n]) {
        n++;
    }
    return n;
}

/* --- numbers -------------------------------------------------------------- */

/* A number as it is written: whole ones, with a point, with an e. False: it is none. */
static bool number(const char *s, double *v, int64_t *whole)
{
    const bool minus = *s == '-';
    s += *s == '-' || *s == '+';
    double d = 0;
    int64_t w = 0;
    uint32_t digits = 0;
    for (; *s >= '0' && *s <= '9'; s++, digits++) {
        d = d * 10 + (*s - '0');
        w = (int64_t)((uint64_t)w * 10u + (uint64_t)(*s - '0'));
    }
    if (*s == '.' || *s == ',') {
        double unit = 0.1;
        for (s++; *s >= '0' && *s <= '9'; s++, digits++, unit /= 10) {
            d += unit * (*s - '0');
        }
    }
    if (digits && (*s == 'e' || *s == 'E')) {
        s++;
        const bool down = *s == '-';
        s += *s == '-' || *s == '+';
        uint32_t e = 0;
        for (; *s >= '0' && *s <= '9' && e < 400u; s++) {
            e = e * 10u + (uint32_t)(*s - '0');
        }
        for (; e; e--) {
            d = down ? d / 10 : d * 10;
        }
    }
    s += *s == 'f' || *s == 'F';
    *v = minus ? -d : d;
    *whole = minus ? -w : w;
    return digits && !*s;
}

/* --- lists and maps ------------------------------------------------------- */

static void clear(uint8_t *p, uint64_t n)
{
    for (uint64_t i = 0; i < n; i++) {
        p[i] = 0;
    }
}

/* A new one of a struct, as the engine makes it: a row of a table has functions of its own (in front of it lies where they are), a text is never empty bytes.
   One of nothing but zeros stood well for as long as it was there, and the game fell when the engine ended it: with the table, on the way to another story. `type`: none, and zeros are right. */
static void begin(uint8_t *at, uint32_t size, const uint8_t *type)
{
    clear(at, size);
    if (type) {
        typedef void (*Begin)(const uint8_t *type, uint8_t *at, int32_t n);
        (*(const Begin *)(const void *)(rdp(type) + TY_BEGIN))(type, at, 1);
    }
}

/* One of a list: what is in it, how many, how many there is room for. from 1; 0: one more. */
static uint8_t *of_list(uint8_t *a, uint32_t size, const uint8_t *type, uint32_t no)
{
    uint8_t *p = rdp(a);
    const uint32_t n = rd32(a + 8), room = rd32(a + 12);
    if (!no || no == n + 1u) {
        if (n >= room) {
            const uint32_t more = n + (n >> 2) + 4u;
            p = g_mem(p, (uint64_t)more * size, 0);
            if (!p) {
                return NULL;
            }
            wrp(a, p);
            wr32(a + 12, more);
        }
        begin(p + (uint64_t)n * size, size, type);
        wr32(a + 8, n + 1u);
        g_o2n_ob_made++;
        return p + (uint64_t)n * size;
    }
    return no <= n ? p + (uint64_t)(no - 1u) * size : NULL;
}

typedef struct { /* a map in memory: a list with gaps, which of it is used, the buckets */
    uint8_t *m;
    uint32_t value, next, bucket, size; /* where these are in one of it, and how long it is */
} Map;

static bool used(const uint8_t *m, uint32_t i)
{
    const uint8_t *const far = rdp(m + 0x20);
    return i < rd32(m + 0x28) && rd32((far ? far : m + 0x10) + 4u * (i >> 5)) >> (i & 31u) & 1u;
}

static uint32_t name_hash(const uint32_t id[2])
{
    const uint32_t block = id[0] >> 16, off = id[0] & 0xFFFFu;
    return (block << 19) + block + (off << 16) + off + (off >> 4) + id[1];
}

static bool same(const uint8_t *a, const uint8_t *b, uint32_t n)
{
    while (n && *a == *b) {
        a++;
        b++;
        n--;
    }
    return !n;
}

static uint32_t *buckets(uint8_t *m)
{
    uint8_t *const far = rdp(m + 0x40);
    return (uint32_t *)(void *)(far ? far : m + 0x38);
}

/* The engine's own number for a key, checked on what is in the map already: where one lies says how it was counted. */
static bool counted_so(const Map *k, uint32_t keyn, bool name)
{
    const uint32_t n = rd32(k->m + 8), hash = rd32(k->m + 0x48);
    const uint8_t *const d = rdp(k->m);
    for (uint32_t i = 0, seen = 0; i < n && seen < 4u; i++) {
        if (used(k->m, i)) {
            const uint8_t *const e = d + (uint64_t)i * k->size;
            const uint32_t h = name ? name_hash((const uint32_t *)(const void *)e) : keyn == 1u ? e[0] : rd32(e);
            if (hash && rd32(e + k->bucket) != (h & (hash - 1u))) {
                return false;
            }
            seen++;
        }
    }
    return true;
}

/* The value that goes by this key; `make`: it is made if it is not there, `type`: a struct's. */
static uint8_t *of_map(const Map *k, const uint8_t *key, uint32_t keyn, bool name, bool make, const uint8_t *type)
{
    const uint32_t n = rd32(k->m + 8);
    uint8_t *d = rdp(k->m);
    for (uint32_t i = 0; i < n; i++) {
        uint8_t *const e = d + (uint64_t)i * k->size;
        if (used(k->m, i) && same(e, key, keyn)) {
            return e + k->value;
        }
    }
    if (!make || !counted_so(k, keyn, name)) {
        return NULL;
    }
    /* one more behind the last: the gaps stay, the engine fills them itself */
    if (n >= rd32(k->m + 12)) {
        const uint32_t more = n + (n >> 2) + 4u;
        d = g_mem(d, (uint64_t)more * k->size, 0);
        if (!d) {
            return NULL;
        }
        wrp(k->m, d);
        wr32(k->m + 12, more);
    }
    uint32_t most = rd32(k->m + 0x2C);
    if (most < 128u) { /* a map that has never held anything: four words lie in it */
        most = 128u;
        wr32(k->m + 0x2C, most);
    }
    uint8_t *bits = rdp(k->m + 0x20);
    if (n >= most) {
        const uint32_t words = (n + (n >> 1) + 159u) >> 5;
        uint8_t *const b = g_mem(NULL, 4ull * words, 0);
        if (!b) {
            return NULL;
        }
        clear(b, 4ull * words);
        const uint8_t *const old = bits ? bits : k->m + 0x10;
        for (uint32_t i = 0; i < (n + 31u) >> 5; i++) {
            wr32(b + 4u * i, rd32(old + 4u * i));
        }
        wrp(k->m + 0x20, b); /* (the old words stay where they are: a few bytes, once) */
        wr32(k->m + 0x2C, words * 32u);
        bits = b;
    }
    uint8_t *const w = (bits ? bits : k->m + 0x10) + 4u * (n >> 5);
    wr32(w, rd32(w) | 1u << (n & 31u));
    wr32(k->m + 0x28, n + 1u);
    wr32(k->m + 8, n + 1u);
    if (!n) {
        wr32(k->m + 0x30, UINT32_MAX);
        wr32(k->m + 0x34, 0);
    }
    uint8_t *const e = d + (uint64_t)n * k->size;
    clear(e, k->size);
    begin(e + k->value, k->next - k->value, type);
    for (uint32_t i = 0; i < keyn; i++) {
        e[i] = key[i];
    }
    /* the buckets: as many as the engine takes for so many, and all of them dealt anew when they have become too few */
    const uint32_t count = n + 1u - rd32(k->m + 0x34);
    uint32_t want = 1;
    while (count >= 4u && want < count / 2u + 8u) {
        want *= 2u;
    }
    const uint32_t hash = rd32(k->m + 0x48);
    uint32_t from = n;
    if (hash < want) {
        uint32_t *const b = want > 1u ? g_mem(NULL, 4ull * want, 0) : (uint32_t *)(void *)(k->m + 0x38);
        if (!b) {
            wr32(k->m + 0x28, n);
            wr32(k->m + 8, n);
            return NULL;
        }
        for (uint32_t i = 0; i < want; i++) {
            b[i] = UINT32_MAX;
        }
        wrp(k->m + 0x40, want > 1u ? b : NULL);
        wr32(k->m + 0x48, want);
        from = 0;
    }
    const uint32_t have = rd32(k->m + 0x48);
    uint32_t *const b = buckets(k->m);
    for (uint32_t i = from; i <= n; i++) {
        if (used(k->m, i)) {
            uint8_t *const x = d + (uint64_t)i * k->size;
            const uint32_t h = (name ? name_hash((const uint32_t *)(const void *)x) : keyn == 1u ? x[0] : rd32(x)) & (have - 1u);
            wr32(x + k->next, b[h]);
            wr32(x + k->bucket, h);
            b[h] = i;
        }
    }
    g_o2n_ob_made++;
    return e + k->value;
}

/* --- one line ------------------------------------------------------------- */

typedef struct {
    uint8_t *at;         /* the bytes meant so far */
    const uint8_t *type; /* what they are: a struct's or the thing's type; or */
    const uint8_t *field;
    bool table;
} Spot;

static uint64_t kind(const uint8_t *field)
{
    return *(const uint64_t *)(const void *)(rdp(field + FI_CLASS) + 0x10);
}

static int64_t in_enum(const uint8_t *e, const char *s, uint32_t n, bool *there)
{
    const uint8_t *const d = rdp(e + EN_NAMES);
    const uint32_t count = rd32(e + EN_NAMES + 8u);
    for (uint32_t i = 0; d && i < count && i < 4096u; i++) {
        uint32_t k;
        bool wide;
        const uint8_t *const l = letters(rd32(d + 16u * i), &k, &wide);
        /* "EPose::PoseA" is PoseA */
        uint32_t from = 0;
        for (uint32_t c = 0; !wide && c + 1u < k; c++) {
            from = l[c] == ':' && l[c + 1u] == ':' ? c + 2u : from;
        }
        bool ok = !wide && l && (k - from == n || k == n);
        const uint32_t skip = k == n ? 0u : from;
        for (uint32_t c = 0; ok && c < n; c++) {
            ok = low(l[skip + c]) == low((uint8_t)s[c]);
        }
        if (ok) {
            *there = true;
            return *(const int64_t *)(const void *)(d + 16u * i + 8u);
        }
    }
    *there = false;
    return 0;
}

static void put(uint8_t *at, uint32_t size, int64_t v)
{
    for (uint32_t i = 0; i < size && i < 8u; i++) {
        at[i] = (uint8_t)((uint64_t)v >> (8u * i));
    }
}

/* A key out of its letters, as the map has it. */
static bool key_of(const uint8_t *field, const char *s, uint32_t n, uint8_t to[8], uint32_t *size, bool *name)
{
    const uint64_t k = kind(field);
    *size = rd32(field + FI_SIZE);
    *name = (k & IS_NAME) != 0;
    char b[64];
    if (*name) {
        name_of((uint32_t *)(void *)to, s, n);
        return *size == 8u;
    }
    if ((*size != 1u && *size != 4u) || n >= sizeof(b)) {
        return false;
    }
    const uint8_t *const e = k & IS_ENUM ? rdp(field + FI_OF2) : k & IS_BYTE ? rdp(field + FI_OF) : NULL;
    int64_t v = 0;
    bool there = false;
    if (e) {
        v = in_enum(e, s, n, &there);
    }
    if (!there) {
        for (uint32_t i = 0; i < n; i++) {
            b[i] = s[i];
        }
        b[n] = 0;
        double d;
        if (!(k & (IS_NUMBER | IS_ENUM | IS_BYTE)) || !number(b, &d, &v)) {
            return false;
        }
    }
    put(to, *size, v);
    return true;
}

static bool step(Spot *p, const char *s, uint32_t n);
static bool set(const Spot *p, const char *s);

/* The one of a list whose fields have these numbers: "name=value,name=value"; made with them if there is none. */
static uint8_t *like(uint8_t *list, const uint8_t *of, const char *s, uint32_t n)
{
    const uint32_t size = rd32(of + FI_SIZE), count = rd32(list + 8);
    const uint8_t *const type = rdp(of + FI_OF);
    for (uint32_t i = 0; i <= count; i++) {
        uint8_t *const e = i < count ? rdp(list) + (uint64_t)i * size : of_list(list, size, type, 0);
        bool same = e != NULL;
        for (uint32_t at = 0; same && at < n;) {
            uint32_t eq = at, to;
            while (eq < n && s[eq] != '=') {
                eq++;
            }
            for (to = eq; to < n && s[to] != ','; to++) {
            }
            char v[24];
            const uint32_t k = to - eq - 1u;
            Spot p = {e, type, NULL, false};
            if (to <= eq + 1u || k >= sizeof(v) || !step(&p, s + at, eq - at) || !(kind(p.field) & (IS_NUMBER | IS_ENUM))) {
                return NULL;
            }
            for (uint32_t j = 0; j < k; j++) {
                v[j] = s[eq + 1u + j];
            }
            v[k] = 0;
            if (i == count) {
                same = set(&p, v);
            } else {
                double d;
                int64_t w;
                const uint32_t z = rd32(p.field + FI_SIZE);
                if (!number(v, &d, &w)) {
                    return NULL;
                }
                for (uint32_t j = 0; j < z && j < 8u && same; j++) {
                    same = p.at[j] == (uint8_t)((uint64_t)w >> (8u * j));
                }
            }
            at = to + 1u;
        }
        if (same) {
            return e;
        }
    }
    return NULL;
}

/* One step on the way. */
static bool step(Spot *p, const char *s, uint32_t n)
{
    const bool one = n && s[0] == '#';
    s += one;
    n -= one;
    const bool make = !(one && n && s[0] == '?');
    s += !make;
    n -= !make;
    if (one && p->table) { /* a row */
        const Map rows = {p->at + TA_ROWS, 8, 16, 20, 24};
        uint8_t key[8];
        name_of((uint32_t *)(void *)key, s, n);
        const uint8_t *const type = rdp(p->at + TA_TYPE);
        uint8_t *const v = type ? of_map(&rows, key, 8, true, make, NULL) : NULL;
        if (!v) {
            return false;
        }
        if (!rdp(v)) { /* it has just been made */
            const uint32_t size = (rd32(type + TY_SIZE) + 15u) & ~15u;
            uint8_t *const row = g_mem(NULL, size ? size : 16u, 16);
            if (!row) {
                return false;
            }
            begin(row, size, type);
            wrp(v, row);
        }
        *p = (Spot){rdp(v), type, NULL, false};
        return true;
    }
    if (one) {
        if (!p->field) {
            return false;
        }
        const uint64_t k = kind(p->field);
        if (k & IS_LIST) {
            const uint8_t *const of = rdp(p->field + FI_OF);
            if (n && s[0] == '=' && (kind(of) & IS_STRUCT)) {
                uint8_t *const e = like(p->at, of, s + 1, n - 1u);
                *p = (Spot){e, rdp(of + FI_OF), of, false};
                return e != NULL;
            }
            uint32_t no = 0;
            for (uint32_t i = 0; i < n && s[0] != '+'; i++) {
                if (s[i] < '0' || s[i] > '9') {
                    return false;
                }
                no = no * 10u + (uint32_t)(s[i] - '0');
            }
            if (!no && s[0] != '+') {
                return false;
            }
            const uint8_t *const type = kind(of) & IS_STRUCT ? rdp(of + FI_OF) : NULL;
            uint8_t *const e = of_list(p->at, rd32(of + FI_SIZE), type, no);
            *p = (Spot){e, type, of, false};
            return e != NULL;
        }
        if (k & IS_MAP) {
            const uint8_t *const of = rdp(p->field + FI_OF), *const to = rdp(p->field + FI_OF2), *const l = p->field + FI_LAYOUT;
            const Map m = {p->at, rd32(l), rd32(l + 4), rd32(l + 8), rd32(l + 12)};
            uint8_t key[8] = {0};
            uint32_t size;
            bool name;
            if (!key_of(of, s, n, key, &size, &name)) {
                return false;
            }
            const uint8_t *const type = kind(to) & IS_STRUCT ? rdp(to + FI_OF) : NULL;
            uint8_t *const v = of_map(&m, key, size, name, make, type);
            *p = (Spot){v, type, to, false};
            return v != NULL;
        }
        return false;
    }
    for (const uint8_t *t = p->type; t; t = rdp(t + TY_SUPER)) {
        for (const uint8_t *f = rdp(t + TY_FIELDS); f; f = rdp(f + FI_NEXT)) {
            if (is(rd32(f + FI_NAME), s, n)) {
                *p = (Spot){p->at + rd32(f + FI_AT), kind(f) & IS_STRUCT ? rdp(f + FI_OF) : NULL, f, false};
                return true;
            }
        }
    }
    return false;
}

/* The game's words are its own memory: as much of it as they need. */
static bool words_in(uint8_t *at, const char *s)
{
    const uint32_t n = len(s);
    uint16_t *const w = g_mem(NULL, 2ull * (n + 3u), 0);
    if (!w) {
        return false;
    }
    const uint32_t k = wide_of(w, n + 3u, s, n);
    /* (what was there is left alone: it may be a part of something larger) */
    wrp(at, w);
    wr32(at + 8, k ? k + 1u : 0u);
    wr32(at + 12, n + 3u);
    return true;
}

/* A list of bytes becomes those of a mod's file: "<file> <place> <size>". It stays as it was when they cannot be read. */
static bool bytes_of(uint8_t *list, const char *s)
{
    uint64_t v[3] = {0, 0, 0};
    for (uint32_t i = 0; i < 3u; i++) {
        if (*s < '0' || *s > '9') {
            return false;
        }
        for (; *s >= '0' && *s <= '9'; s++) {
            v[i] = v[i] * 10u + (uint64_t)(*s - '0');
        }
        s += *s == ' ';
    }
    if (*s || v[0] >= g_files || !v[2] || v[2] > (16u << 20)) {
        return false;
    }
    uint8_t *const b = g_mem(NULL, v[2], 0);
    uint64_t done = 0;
    while (b && done < v[2]) {
        uint64_t got = 0;
        if (o2n_romfs_file_read(&g_file[v[0]], v[1] + done, (uint64_t)(uintptr_t)b + done, v[2] - done, &got) || !got) {
            g_mem(b, 0, 0);
            return false;
        }
        done += got;
    }
    if (!b) {
        return false;
    }
    uint8_t *const old = rdp(list);
    wrp(list, b);
    wr32(list + 8, (uint32_t)v[2]);
    wr32(list + 12, (uint32_t)v[2]);
    if (old) {
        g_mem(old, 0, 0);
    }
    return true;
}

/* A place the world may load later on: it has a thing for each, made from what it says of the others. */
static bool place(uint8_t *list, const char *s)
{
    const uint32_t n = len(s), count = rd32(list + 8);
    uint32_t cut = n, id[2];
    while (cut && s[cut - 1u] != '/') {
        cut--;
    }
    char full[256];
    if (!cut || cut == n || n + (n - cut) + 1u > sizeof(full)) {
        return false;
    }
    for (uint32_t i = 0; i < n; i++) { /* "/Game/A/LV_X.LV_X" */
        full[i] = s[i];
        if (i >= cut) {
            full[n + 1u + i - cut] = s[i];
        }
    }
    full[n] = '.';
    const uint32_t m = n + 1u + n - cut;
    name_of(id, full, m);
    uint8_t *one = NULL;
    for (uint32_t i = 0; i < count; i++) {
        uint8_t *const e = rdp(rdp(list) + 8u * i);
        const uint8_t *const class = e ? rdp(e + OB_CLASS) : NULL;
        Spot p = {e, class, NULL, false};
        if (!e || !step(&p, "WorldAsset", 10) || !(kind(p.field) & IS_SOFT)) {
            continue;
        }
        if (rd32(p.at + 16) == id[0] && rd32(p.at + 20) == id[1]) {
            return true; /* the game's own */
        }
        one = one || !is(rd32(class + OB_NAME), "LevelStreamingDynamic", 21) ? one : e;
    }
    uint8_t *const made = one ? g_make(rdp(one + OB_CLASS), rdp(one + OB_OUTER)) : NULL;
    Spot p = {made, made ? rdp(made + OB_CLASS) : NULL, NULL, false}, q = p;
    full[m < sizeof(full) ? m : sizeof(full) - 1u] = 0;
    if (!made || !step(&p, "WorldAsset", 10) || !set(&p, full)) {
        return false;
    }
    if (step(&q, "bLocked", 7)) { /* as the others are */
        (void)set(&q, "true");
    }
    /* What has become of each, in ULevelStreaming: 0 taken out of the world, 1 not loaded, ... The world says so of those it finds when it is loaded itself, and would pass over this one. */
    enum { LEVEL_IS = 0xB8 };
    if (!made[LEVEL_IS]) {
        made[LEVEL_IS] = 1u;
    }
    uint8_t *const to = of_list(list, 8, NULL, 0);
    if (to) {
        wrp(to, made);
    }
    return to != NULL;
}

static bool set(const Spot *p, const char *s)
{
    if (!p->field) {
        return false;
    }
    const uint64_t k = kind(p->field);
    const uint32_t n = len(s), size = rd32(p->field + FI_SIZE);
    if ((k & IS_LIST) && !n) {
        wr32(p->at + 8, 0); /* (what was in it is left alone) */
        return true;
    }
    if ((k & IS_LIST) && s[0] == '+') {
        return (kind(rdp(p->field + FI_OF)) & IS_THING) && place(p->at, s + 1);
    }
    if (k & IS_BOOL) {
        const uint8_t *const b = p->field + FI_OF; /* its size, the byte, the bit in it, and what else of the byte is its */
        const bool on = (n == 4u && low((uint8_t)s[0]) == 't') || (n && s[0] >= '1' && s[0] <= '9');
        uint8_t *const at = p->at + b[1];
        *at = (uint8_t)((*at & ~b[3]) | (on ? b[2] : 0u));
        return true;
    }
    if (k & (IS_ENUM | IS_NUMBER)) {
        const uint8_t *const e = k & IS_ENUM ? rdp(p->field + FI_OF2) : k & IS_BYTE ? rdp(p->field + FI_OF) : NULL;
        bool there = false;
        int64_t v = e ? in_enum(e, s, n, &there) : 0;
        double d = (double)v;
        if (!there && !number(s, &d, &v)) {
            return false;
        }
        if (k & IS_FLOAT) {
            *(float *)(void *)p->at = (float)d;
        } else if (k & IS_DOUBLE) {
            *(double *)(void *)p->at = d;
        } else {
            put(p->at, size, v);
        }
        return true;
    }
    if ((k & IS_LIST) && s[0] == '@' && rd32(rdp(p->field + FI_OF) + FI_SIZE) == 1u) {
        return bytes_of(p->at, s + 1);
    }
    if (k & IS_NAME) {
        name_of((uint32_t *)(void *)p->at, s, n);
        return true;
    }
    if (k & IS_STR) {
        return words_in(p->at, s);
    }
    if (k & IS_SOFT) { /* who it was found to be (nobody, now), and the name it goes by */
        wr32(p->at, UINT32_MAX);
        wr32(p->at + 4, 0);
        wr32(p->at + 8, 0);
        name_of((uint32_t *)(void *)(p->at + 16), s, n);
        wrp(p->at + 24, NULL);
        wr32(p->at + 32, 0);
        wr32(p->at + 36, 0);
        return true;
    }
    if ((k & IS_STRUCT) && (is(rd32(p->type + OB_NAME), "SoftObjectPath", 14) || is(rd32(p->type + OB_NAME), "SoftClassPath", 13))) {
        name_of((uint32_t *)(void *)p->at, s, n);
        wrp(p->at + 8, NULL);
        wr32(p->at + 16, 0);
        wr32(p->at + 20, 0);
        return true;
    }
    return false;
}

/* "/Game/L10N/en/..." is the thing in that language; one without is the first, Japanese. */
static bool in_language(const uint8_t *thing, const char *words)
{
    const uint8_t *o = rdp(thing + OB_OUTER);
    while (o && rdp(o + OB_OUTER)) {
        o = rdp(o + OB_OUTER);
    }
    uint32_t n;
    bool wide;
    const uint8_t *const l = o ? letters(rd32(o + OB_NAME), &n, &wide) : NULL;
    static const char k[] = "/game/l10n/";
    if (!l || wide) {
        return false;
    }
    uint32_t i = 0;
    while (i < sizeof(k) - 1u && i < n && low(l[i]) == (uint8_t)k[i]) {
        i++;
    }
    if (i < sizeof(k) - 1u) {
        return words[0] == 'j' && words[1] == 'a';
    }
    uint32_t c = 0;
    while (words[c] && i + c < n && low(l[i + c]) == low((uint8_t)words[c])) {
        c++;
    }
    return (!words[c] || words[c] == ',') && i + c < n && l[i + c] == '/';
}

/* "/Game/Astrea/..." and "/Game/L10N/en/Astrea/..." are the second story's. */
static bool second_story(const uint8_t *thing)
{
    const uint8_t *o = rdp(thing + OB_OUTER);
    while (o && rdp(o + OB_OUTER)) {
        o = rdp(o + OB_OUTER);
    }
    uint32_t n;
    bool wide;
    const uint8_t *const l = o ? letters(rd32(o + OB_NAME), &n, &wide) : NULL;
    static const char k[] = "/astrea/";
    if (!l || wide) {
        return false;
    }
    /* the second part of the way, or the fourth behind a language */
    const uint32_t want = n > 7u && low(l[6]) == 'l' && l[7] == '1' ? 4u : 2u;
    uint32_t i = 0, c = 0;
    for (uint32_t parts = 0; i < n; i++) {
        parts += l[i] == '/';
        if (parts == want) {
            break;
        }
    }
    while (k[c] && i + c < n && low(l[i + c]) == (uint8_t)k[c]) {
        c++;
    }
    return !k[c];
}

static bool spoken(const uint8_t *thing, const char *words)
{
    for (const char *w = words; *w;) {
        const uint32_t n = w[0] == 'a' && w[1] == 's' ? 6u : w[0] == 'm' && w[1] == 'a' ? 4u : 0u; /* astrea, main */
        if (n ? second_story(thing) != (n == 6u) : !in_language(thing, w)) {
            return false;
        }
        while (*w && *w != ',') {
            w++;
        }
        w += *w == ',';
    }
    return true;
}

static bool package_is(const uint8_t *thing, const char *path)
{
    const uint8_t *o = rdp(thing + OB_OUTER);
    while (o && rdp(o + OB_OUTER)) {
        o = rdp(o + OB_OUTER);
    }
    return o && is(rd32(o + OB_NAME), path, len(path));
}

static void change(uint8_t *thing, const O2nObjThing *t)
{
    const uint8_t *const class = rdp(thing + OB_CLASS);
    const Spot root = {thing, class, NULL, is(rd32(class + OB_NAME), "DataTable", 9)};
    enum { STEPS = 12 };
    Spot way[STEPS + 1];        /* where the last line's steps have led to: most lines share them with the one before */
    uint32_t ends[STEPS + 1];
    uint32_t known = 0;
    const char *last = NULL;
    way[0] = root;
    ends[0] = 0;
    for (uint32_t i = t->first; i < t->first + t->n; i++) {
        const O2nObjLine *const l = &g_l[i];
        if (l->words && !spoken(thing, l->words)) {
            continue;
        }
        const char *const w = l->way;
        uint32_t k = 0;
        for (; last && k < known; k++) {
            const uint32_t from = ends[k], to = ends[k + 1u];
            uint32_t c = from;
            while (c < to && w[c] == last[c] && w[c]) {
                c++;
            }
            if (c < to || (w[to - 1u] != '/' && w[to])) {
                break;
            }
            /* (one more behind the last is another one each time) */
            if (w[from] == '#' && w[from + 1u] == '+') {
                break;
            }
        }
        last = w;
        known = k;
        bool ok = true;
        uint32_t at = ends[k];
        while (ok && w[at] && known < STEPS) {
            uint32_t n = 0;
            while (w[at + n] && w[at + n] != '/') {
                n++;
            }
            way[known + 1u] = way[known];
            ok = step(&way[known + 1u], w + at, n);
            if (ok) {
                at += n + (w[at + n] == '/');
                ends[++known] = at;
            }
        }
        ok = ok && !w[at] && set(&way[known], l->value);
        if (ok) {
            g_o2n_ob_done++;
        } else {
            g_o2n_ob_lost++;
            g_o2n_ob_line = i + 1u;
        }
    }
}

/* --- the end of loading a thing ------------------------------------------- */

static uint32_t slot_of(uint32_t id)
{
    return (id * 0x9E3779B1u) >> 22;
}

static void names(void)
{
    uint32_t none = 0;
    if (!__atomic_compare_exchange_n(&g_state, &none, 1u, false, __ATOMIC_ACQUIRE, __ATOMIC_ACQUIRE)) {
        while (__atomic_load_n(&g_state, __ATOMIC_ACQUIRE) != 2u) {
            __asm__ volatile("yield");
        }
        return;
    }
    uint32_t model[2];
    name_of(model, "SkeletalMesh", 12);
    g_model = model[0];
    for (uint32_t i = 0; i < g_things; i++) {
        uint32_t id[2];
        name_of(id, g_t[i].name, len(g_t[i].name));
        g_t[i].id = id[0];
        uint32_t s = slot_of(id[0]);
        while (g_slot[s]) {
            s = (s + 1u) & 1023u;
        }
        g_slot[s] = (uint16_t)(i + 1u);
    }
    __atomic_store_n(&g_state, 2u, __ATOMIC_RELEASE);
}

/* A mod's model may ask for a material that only a PC can use, or that is nowhere: the game itself goes through these places without looking, and falls. One
   of the model's others stands in. */
static void no_empty_place(uint8_t *model)
{
    uint8_t *const slot = rdp(model + MO_SLOTS);
    const uint32_t n = rd32(model + MO_SLOTS + 8u);
    const uint8_t *some = NULL;
    for (uint32_t i = 0; slot && i < n && n <= 256u && !some; i++) {
        some = rdp(slot + MO_SLOT * i);
    }
    for (uint32_t i = 0; some && i < n; i++) {
        if (!rdp(slot + MO_SLOT * i)) {
            wrp(slot + MO_SLOT * i, some);
            g_o2n_ob_slots++;
        }
    }
}

static void loaded(uint8_t *thing)
{
    const bool fresh = rd32(thing + OB_FLAGS) >> 12 & 1u;
    g_loaded(thing);
    if (__builtin_expect(!fresh, 0)) {
        return;
    }
    if (__builtin_expect(__atomic_load_n(&g_state, __ATOMIC_ACQUIRE) != 2u, 0)) {
        names();
    }
    if (__builtin_expect(rd32(rdp(thing + OB_CLASS) + OB_NAME) == g_model, 0)) {
        no_empty_place(thing);
    }
    const uint32_t id = rd32(thing + OB_NAME);
    for (uint32_t s = slot_of(id); __builtin_expect(g_slot[s] != 0, 0); s = (s + 1u) & 1023u) {
        const O2nObjThing *const t = &g_t[g_slot[s] - 1u];
        if (t->id == id && !(rd32(thing + OB_FLAGS) & 0x10u) && (!t->path || package_is(thing, t->path))) {
            g_o2n_ob_seen++;
            change(thing, t);
        }
    }
}

void o2n_objects_files(const O2nRomfsHandle *files, uint32_t n)
{
    g_file = files;
    g_files = n;
}

/* --- whose armour the hero wears ------------------------------------------ */

typedef bool (*Wears)(const uint8_t *who, uint32_t what);
typedef uint32_t (*Said)(uint32_t what);
static Wears g_wears;
static Said g_whose, g_sign;
static uint32_t g_like;
#define PARTY_WHO 0x08u    /* his number, 1 the hero; the half-word at 4 is 1 for one of the party */
#define PARTY_WORN 0x28Cu  /* what he has on, five numbers of two bytes */
#define WOMENS 0x64u       /* everybody the women's armour is for, and the men's */
#define MENS 0x51Au
#define HERO_ONLY 0x107Du  /* made for the hero alone, with his sign */

static bool wears(const uint8_t *who, uint32_t what)
{
    if (__builtin_expect(g_like != 0, 0) && rd32(who + PARTY_WHO) == 1u && (rd32(who + 4) & 0xFFFFu) == 1u) {
        const uint32_t all = g_whose(what);
        if (all == WOMENS || all == MENS) {
            bool on = all >> g_like & 1u;
            for (uint32_t i = 0; i < 5u; i++) { /* what is on already stays in the list */
                on |= (who[PARTY_WORN + 2u * i] | (uint32_t)who[PARTY_WORN + 2u * i + 1u] << 8) == (what & 0xFFFFu);
            }
            return on;
        }
    }
    return g_wears(who, what);
}

static uint32_t sign(uint32_t what)
{
    return __builtin_expect(g_like != 0, 0) && (what & 0xFFFFu) == HERO_ONLY ? 0x21u : g_sign(what);
}

bool o2n_objects_also(uint32_t i, int64_t *from, uint64_t *target)
{
    *from = i ? O2N_OB_SIGN : O2N_OB_WEARS;
    *target = i ? (uint64_t)(uintptr_t)sign : (uint64_t)(uintptr_t)wears;
    return i < 2u;
}

void o2n_objects_also_ready(uint32_t i, uint64_t orig)
{
    if (i) {
        g_sign = (Said)(uintptr_t)orig;
    } else {
        g_wears = (Wears)(uintptr_t)orig;
    }
}

void o2n_objects_hero(uint32_t to)
{
    g_like = g_wears && g_sign && to < 16u ? to : 0u;
}

uint64_t o2n_objects_target(void)
{
    return (uint64_t)(uintptr_t)loaded;
}

const char *o2n_objects_look(const uint8_t *text, uint64_t size, uint32_t at)
{
    static const struct {
        int32_t from;
        uint32_t w[4];
        const char *what;
    } k[] = {{0, {0xd503237fu, 0xa9be7bfdu, 0xf9000bf3u, 0x910003fdu}, "the end of loading"},
             {16, {0xb9400808u, 0x37600088u, 0xf9400bf3u, 0xa8c27bfdu}, "the end of loading"},
             {O2N_OB_NAME + 16, {0xaa0103e8u, 0xaa0003f3u, 0xb4000181u, 0x7940010bu}, "names"},
             {O2N_OB_MEM, {0xd503237fu, 0xd100c3ffu, 0xa9027bfdu, 0x910083fdu}, "memory"},
             {O2N_OB_MAKE, {0xb4000280u, 0xd503237fu, 0xd10183ffu, 0xa9047bfdu}, "making a thing"},
             {O2N_OB_WEARS + 16, {0xaa0003f3u, 0x2a0103e0u, 0x2a0103f4u, 0x97fef005u}, "armour"},
             {O2N_OB_WHOSE + 16, {0x2a0003f3u, 0x2a1f03e0u, 0x530c3e68u, 0x7100211fu}, "whose armour"},
             {O2N_OB_SIGN + 16, {0x2a0003f4u, 0x940a2ebbu, 0x12003c08u, 0x71000d1fu}, "armour's signs"}};
    for (uint32_t i = 0; i < sizeof(k) / sizeof(k[0]); i++) {
        const int64_t p = (int64_t)at + k[i].from;
        if (p < 0 || (uint64_t)p + sizeof(k[i].w) > size) {
            return k[i].what;
        }
        for (uint32_t w = 0; w < 4u; w++) {
            if (o2n_rd32(text + p + 4u * w) != k[i].w[w]) {
                return k[i].what;
            }
        }
    }
    return NULL;
}

void o2n_objects_ready(uint64_t orig, uint64_t at)
{
    g_loaded = (Loaded)(uintptr_t)orig;
    g_name = (Name)(uintptr_t)(at + (int64_t)O2N_OB_NAME);
    g_mem = (Mem)(uintptr_t)(at + (int64_t)O2N_OB_MEM);
    g_names = (const uint8_t *)(uintptr_t)(at + (int64_t)O2N_OB_NAMES);
    g_make = (Make)(uintptr_t)(at + (int64_t)O2N_OB_MAKE);
    g_whose = (Said)(uintptr_t)(at + (int64_t)O2N_OB_WHOSE);
}

void o2n_objects_lists(O2nObjThing *t, uint32_t things, const O2nObjLine *l, uint32_t lines)
{
    g_t = t;
    g_things = things < 512u ? things : 512u;
    g_l = l;
    g_lines = lines;
}
