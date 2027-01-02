/* The game's sounds, packed without any loss. See hcz.h. What is known of the format itself (its order, its short codes, its cipher) is known from vgmstream's clHCA (ISC licence). */

#include "o2n/hcz.h"

#include <stddef.h>
#include <string.h>

#ifdef __ARM_NEON
#include <arm_neon.h>
#endif

static const uint16_t k_table[HCZ_TABLE / 2u] = {
#include "hcz_table.h"
};

#define BANDS 128u
#define PARTS_OF 8u          /* a frame's eighths, one after the other */
#define ONE 4096u            /* all shares of a list together */
#define LOW (1u << 16)       /* a state never stays below it */
#define START 40             /* how loud it is taken to be below the lowest band */
#define HEAD 4u
#define WAVE_BYTES 12u
#define PART_BYTES 4u
#define SYMBOLS 600000u      /* more than a piece can hold: frames of 256 bytes, two channels */

/* How finely a band is quantized, by how far its loudness stands over the noise. */
static const uint8_t k_invert[66] = {14, 14, 14, 14, 14, 14, 13, 13, 13, 13, 13, 13, 12, 12, 12, 12, 12, 12, 11, 11, 11, 11, 11, 11, 10, 10, 10, 10, 10, 10, 10, 9, 9, 9, 9, 9, 9, 8, 8, 8, 8, 8, 8, 7, 6, 6, 5, 4, 4, 4, 3, 3, 3, 2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1};

/* The short codes of the seven coarsest ways: how many bits are looked at, and for what is seen there its length and its number. */
static const uint8_t k_look[8] = {0, 2, 3, 3, 4, 4, 4, 4};
static const uint8_t k_length[8][16] = {{0}, {1, 1, 2, 2}, {2, 2, 2, 2, 2, 2, 3, 3}, {2, 2, 3, 3, 3, 3, 3, 3}, {3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 4, 4}, {3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 4, 4, 4, 4, 4, 4}, {3, 3, 3, 3, 3, 3, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4}, {3, 3, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4}};
static const int8_t k_number[8][16] = {{0}, {0, 0, 1, -1}, {0, 0, 1, 1, -1, -1, 2, -2}, {0, 0, 1, -1, 2, -2, 3, -3}, {0, 0, 1, 1, -1, -1, 2, 2, -2, -2, 3, 3, -3, -3, 4, -4}, {0, 0, 1, 1, -1, -1, 2, 2, -2, -2, 3, -3, 4, -4, 5, -5}, {0, 0, 1, 1, -1, -1, 2, -2, 3, -3, 4, -4, 5, -5, 6, -6}, {0, 0, 1, -1, 2, -2, 3, -3, 4, -4, 5, -5, 6, -6, 7, -7}};

static const uint16_t *g_list, *g_loud, *g_step, *g_kind; /* the table's four parts */
static uint16_t g_crc[256];
static uint8_t g_code[8][16], g_bits[8][16]; /* [way][number + 7]: the code and its length */
static uint8_t g_long[2048];                 /* how many bits a number has */
static uint8_t g_level[256];                 /* how loud it is round a band, 0..255, to one of 16 */
static uint8_t g_rel[8][8], g_had[8][8];     /* [way][number without its sign]: beside the largest there can be, 0..255; what a band has had, one of 4 */
static const uint8_t k_when[8] = {12, 12, 12, 12, 8, 8, 4, 0}; /* how many eighths are still to come, one of 4, times 4 */
static const uint8_t k_had[8] = {0, 0, 0, 1, 1, 2, 2, 3};
HczCount *g_hcz_count;

typedef struct {
    uint64_t key;
    uint8_t kind, there;
    uint8_t open[256], lock[256];
} Cipher;

struct HczRoom {
    Cipher c;
    uint8_t loud[2][2][BANDS]; /* of this frame and the one before */
    uint8_t way[2][BANDS], had[2][BANDS];
    uint16_t most[2][BANDS];
    uint8_t frame[HCZ_FRAME + 16], before[HCZ_FRAME + 16];
    /* for packing only */
    int16_t q[PARTS_OF][2][BANDS];
    uint32_t sym[SYMBOLS];
    uint8_t bits[HCZ_PIECE + 4096], twice[HCZ_PIECE];
};

uint32_t hcz_room(void)
{
    return (uint32_t)offsetof(struct HczRoom, q);
}

uint32_t hcz_pack_room(void)
{
    return (uint32_t)sizeof(struct HczRoom);
}

/* --- what both ways share --- */

static uint32_t level_of(uint32_t e)
{
    const uint32_t v = e < 8 ? e : e < 16 ? 8 + (e - 8) / 2 : e < 32 ? 12 + (e - 16) / 3 : e < 64 ? 17 + (e - 32) / 6 : e < 128 ? 22 + (e - 64) / 13 : e < 224 ? 27 + (e - 128) / 24 : 31;
    return v < 4 ? 0 : v < 8 ? 1 : (v - 4) / 2;
}

bool hcz_start(const uint16_t *t)
{
    for (uint32_t i = 0; i < HCZ_LISTS * 16u + HCZ_LOUD * HCZ_LOUDS + 12u; i++) { /* each list goes up and ends at 4096 */
        const uint32_t loud = HCZ_LISTS * 16u, step = loud + HCZ_LOUD * HCZ_LOUDS, kind = step + 8u;
        const uint32_t n = i < loud ? 16u : i < step ? HCZ_LOUDS : i < kind ? 8u : 4u, from = i < loud ? i % 16u : i < step ? (i - loud) % HCZ_LOUDS : i < kind ? i - step : i - kind;
        if (t[i] > ONE || (from && t[i] < t[i - 1]) || (from == n - 1u && t[i] != ONE)) {
            return false;
        }
    }
    g_loud = t + HCZ_LISTS * 16u;
    g_step = g_loud + HCZ_LOUD * HCZ_LOUDS;
    g_kind = g_step + 8;
    for (uint32_t i = 0; i < 256u; i++) {
        uint32_t c = i << 8;
        for (int k = 0; k < 8; k++) {
            c = c & 0x8000u ? (c << 1) ^ 0x8005u : c << 1;
        }
        g_crc[i] = (uint16_t)c;
        g_level[i] = (uint8_t)level_of(i);
    }
    for (uint32_t w = 1; w < 8u; w++) {
        for (uint32_t i = 1u << k_look[w]; i-- > 0;) { /* the first of those that are seen for a number is its code */
            const uint32_t at = (uint32_t)(k_number[w][i] + 7), len = k_length[w][i];
            g_code[w][at] = (uint8_t)(i >> (k_look[w] - len));
            g_bits[w][at] = (uint8_t)len;
        }
        for (uint32_t a = 0; a <= w; a++) {
            g_rel[w][a] = (uint8_t)(a * 255u / w);
            g_had[w][a] = k_had[a * 7u / w];
        }
    }
    for (uint32_t i = 1; i < 2048u; i++) {
        g_long[i] = (uint8_t)(g_long[i >> 1] + 1u);
    }
    g_list = t;
    return true;
}

bool hcz_ready(void)
{
    return hcz_start(k_table);
}

static void nibbles(uint8_t *r, uint32_t key)
{
    const uint32_t mul = ((key & 1u) << 3) | 5u, add = (key & 0xEu) | 1u;
    key >>= 4;
    for (uint32_t i = 0; i < 16u; i++) {
        key = (key * mul + add) & 0xFu;
        r[i] = (uint8_t)key;
    }
}

static void cipher(Cipher *c, uint64_t key, uint8_t kind)
{
    if (c->there && c->key == key && c->kind == kind) {
        return;
    }
    c->key = key;
    c->kind = kind;
    c->there = 1;
    uint8_t *const o = c->open;
    if (kind == 56u && key) {
        uint8_t k[8], row[16], col[16], base[256];
        uint64_t v = key - 1u;
        for (uint32_t i = 0; i < 7u; i++, v >>= 8) {
            k[i] = (uint8_t)v;
        }
        const uint8_t seed[16] = {k[1], k[1] ^ k[6], k[2] ^ k[3], k[2], k[2] ^ k[1], k[3] ^ k[4], k[3], k[3] ^ k[2], k[4] ^ k[5], k[4], k[4] ^ k[3], k[5] ^ k[6], k[5], k[5] ^ k[4], k[6] ^ k[1], k[6]};
        nibbles(row, k[0]);
        for (uint32_t i = 0; i < 16u; i++) {
            nibbles(col, seed[i]);
            for (uint32_t j = 0; j < 16u; j++) {
                base[16u * i + j] = (uint8_t)(row[i] << 4 | col[j]);
            }
        }
        uint32_t at = 1, x = 0;
        memset(o, 0, 256);
        for (uint32_t i = 0; i < 256u; i++) {
            x = (x + 17u) & 0xFFu;
            if (base[x] != 0 && base[x] != 0xFFu && at < 255u) {
                o[at++] = base[x];
            }
        }
        o[0xFF] = 0xFF;
    } else if (kind == 1u) {
        uint32_t v = 0;
        for (uint32_t i = 1; i < 255u; i++) {
            v = (v * 13u + 11u) & 0xFFu;
            if (v == 0 || v == 0xFFu) {
                v = (v * 13u + 11u) & 0xFFu;
            }
            o[i] = (uint8_t)v;
        }
        o[0] = 0;
        o[0xFF] = 0xFF;
    } else {
        for (uint32_t i = 0; i < 256u; i++) {
            o[i] = (uint8_t)i;
        }
    }
    memset(c->lock, 0, sizeof(c->lock));
    for (uint32_t i = 0; i < 256u; i++) {
        c->lock[o[i]] = (uint8_t)i;
    }
}

static uint32_t crc(const uint8_t *b, uint32_t n)
{
    uint32_t c = 0;
    for (uint32_t i = 0; i < n; i++) {
        c = ((c << 8) ^ g_crc[((c >> 8) ^ b[i]) & 0xFFu]) & 0xFFFFu;
    }
    return c;
}

/* How finely each band is quantized, from its loudness and the frame's word on the noise. */
static void ways(uint8_t *way, const uint8_t *loud, uint32_t noise)
{
    for (uint32_t i = 0; i < BANDS; i++) {
        const int at = (int)((noise + i) >> 8) + 1 - (5 * (int)loud[i] >> 1);
        way[i] = loud[i] == 0 ? 0 : at < 0 ? 15 : at <= 65 ? k_invert[at] : 0;
    }
}

/* A band's loudness as it is to be expected: from the two below it, and from the frame before. */
static inline int loud_guess(const uint8_t *v, const uint8_t *p, uint32_t i, bool fresh)
{
    if (fresh) {
        return i == 0 ? 32 : i == 1 ? v[0] : (9 * v[i - 1] + 7 * v[i - 2] + 8) >> 4;
    }
    return i < 2 ? p[i] : (5 * v[i - 1] + 4 * v[i - 2] + 2 * p[i - 1] + 3 * p[i] + 2 * p[i < BANDS - 1u ? i + 1u : i] + 8) >> 4;
}

static inline uint32_t loud_list(const uint8_t *v, uint32_t i, int miss)
{
    return ((i < 8u ? 0u : i < 40u ? 1u : 2u) * 16u + (uint32_t)(miss >> 1 > 15 ? 15 : miss >> 1)) * 2u + (i && v[i - 1] == 0);
}

static inline int loud_missed(int miss, int d)
{
    d = d < 0 ? -d : d;
    return (3 * miss + 4 * (d > 9 ? 9 : d) + 2) >> 2;
}

static inline uint32_t list_of(uint32_t way, int round, uint32_t part, uint32_t had)
{
    return (way - 1u) * 256u + g_level[round] * 16u + k_when[part] + had;
}

/* a: the number without its sign. What it makes of how loud it is round the next band. */
static inline int round_next(int round, uint32_t way, uint32_t a)
{
    const int x = way < 8u ? g_rel[way][a] : (int)((a << 8) >> (way - 4u) > 255u ? 255u : (a << 8) >> (way - 4u));
    return round + (x - round) / 4;
}

static inline uint32_t had_next(uint32_t way, uint32_t most)
{
    return way < 8u ? g_had[way][most] : k_had[((most + 1u) * 7u) >> (way - 4u)];
}

/* --- unpacking --- */

typedef struct {
    uint32_t a, b; /* the two states, the next one's first */
    const uint8_t *w, *w_end;
    uint64_t hold; /* plain bits, the next one on top */
    uint32_t held;
    const uint8_t *p, *p_end;
    uint32_t short_; /* something was asked for that is not there */
} In;

static inline void next_state(In *n, uint32_t x)
{
    if (x < LOW) {
        if (n->w + 2 <= n->w_end) {
            x = x << 16 | (uint32_t)n->w[0] | (uint32_t)n->w[1] << 8;
            n->w += 2;
        } else {
            n->short_ = 1;
            x = LOW;
        }
    }
    n->a = n->b;
    n->b = x;
}

static inline uint32_t take16(In *n, const uint16_t *c)
{
    const uint32_t s = n->a & (ONE - 1u);
    uint32_t k;
#ifdef __ARM_NEON
    const uint16x8_t v = vdupq_n_u16((uint16_t)s);
    k = (uint32_t)-(int32_t)vaddvq_s16(vreinterpretq_s16_u16(vaddq_u16(vcleq_u16(vld1q_u16(c), v), vcleq_u16(vld1q_u16(c + 8), v))));
#else
    for (k = 0; c[k] <= s; k++) {
    }
#endif
    const uint32_t from = k ? c[k - 1u] : 0u;
    next_state(n, (c[k] - from) * (n->a >> 12) + s - from);
    return k;
}

static inline uint32_t take(In *n, const uint16_t *c)
{
    const uint32_t s = n->a & (ONE - 1u);
    uint32_t k = 0;
    while (c[k] <= s) {
        k++;
    }
    const uint32_t from = k ? c[k - 1u] : 0u;
    next_state(n, (c[k] - from) * (n->a >> 12) + s - from);
    return k;
}

static inline uint32_t plain(In *n, uint32_t bits) /* 1 .. 24 */
{
    if (n->held < bits) {
        if (n->p + 4 <= n->p_end) {
            n->hold |= (uint64_t)((uint32_t)n->p[0] << 24 | (uint32_t)n->p[1] << 16 | (uint32_t)n->p[2] << 8 | n->p[3]) << (32u - n->held);
            n->p += 4;
            n->held += 32u;
        } else {
            while (n->held <= 56u && n->p < n->p_end) {
                n->hold |= (uint64_t)*n->p++ << (56u - n->held);
                n->held += 8u;
            }
            if (n->held < bits) {
                n->short_ = 1;
                n->held = bits;
            }
        }
    }
    const uint32_t v = (uint32_t)(n->hold >> (64u - bits));
    n->hold <<= bits;
    n->held -= bits;
    return v;
}

typedef struct {
    uint8_t *p, *end;
    uint64_t hold;
    uint32_t held;
    bool full;
} Out;

static inline void put(Out *o, uint32_t v, uint32_t bits) /* up to 24 */
{
    o->hold = o->hold << bits | v;
    o->held += bits;
    if (o->held >= 32u) {
        const uint32_t w = (uint32_t)(o->hold >> (o->held - 32u));
        if (o->end - o->p >= 4) {
            o->p[0] = (uint8_t)(w >> 24);
            o->p[1] = (uint8_t)(w >> 16);
            o->p[2] = (uint8_t)(w >> 8);
            o->p[3] = (uint8_t)w;
            o->p += 4;
        } else {
            o->full = true;
        }
        o->held -= 32u;
    }
}

static bool put_end(Out *o)
{
    while (o->held) {
        const uint32_t n = o->held < 8u ? o->held : 8u;
        if (o->p >= o->end) {
            return false;
        }
        *o->p++ = (uint8_t)((o->hold >> (o->held - n)) << (8u - n));
        o->held -= n;
    }
    return !o->full;
}

static inline void put_number(Out *o, uint32_t way, uint32_t a, uint32_t minus)
{
    if (way < 8u) {
        const uint32_t at = minus ? 7u - a : 7u + a;
        put(o, g_code[way][at], g_bits[way][at]);
    } else if (a) {
        put(o, a << 1 | minus, way - 3u);
    } else {
        put(o, 0, way - 4u);
    }
}

/* The frame in the open, as its numbers say, its last two bytes not yet. false: it would be longer than it is. */
static bool frame_open(HczRoom *r, In *n, const HczWave *w, uint32_t now, bool fresh)
{
    Out o = {r->frame, r->frame + w->frame - 2u, 0, 0, false};
    const uint32_t noise = plain(n, 16), ch = w->channels;
    put(&o, 0xFFFF, 16);
    put(&o, noise, 16);
    for (uint32_t c = 0; c < ch; c++) {
        uint8_t *const v = r->loud[now][c];
        const uint8_t *const p = r->loud[now ^ 1u][c];
        const uint32_t step = take(n, g_step);
        put(&o, step, 3);
        int miss = 6;
        for (uint32_t i = 0; step && i < BANDS; i++) {
            const uint32_t a = take(n, g_loud + loud_list(v, i, miss) * HCZ_LOUDS);
            const int g = loud_guess(v, p, i, fresh), x = a == HCZ_LOUDS - 1u ? (int)plain(n, 6) : a & 1u ? g + (int)((a + 1u) >> 1) : g - (int)(a >> 1);
            v[i] = (uint8_t)x & 63u;
            miss = loud_missed(miss, v[i] - g);
            if (step >= 6u || i == 0) {
                put(&o, v[i], 6);
            } else {
                const int all = (1 << step) - 1, d = v[i] - v[i - 1] + (all >> 1);
                if (d >= 0 && d < all) {
                    put(&o, (uint32_t)d, step);
                } else {
                    put(&o, (uint32_t)all, step);
                    put(&o, v[i], 6);
                }
            }
        }
        if (!step) {
            memset(v, 0, BANDS);
        }
        ways(r->way[c], v, ((noise >> 7) << 8) - (noise & 127u));
        memset(r->had[c], 0, BANDS);
        memset(r->most[c], 0, sizeof(r->most[c]));
    }
    for (uint32_t s = 0; s < PARTS_OF; s++) {
        for (uint32_t c = 0; c < ch; c++) {
            const uint8_t *const way = r->way[c];
            uint8_t *const had = r->had[c];
            uint16_t *const most = r->most[c];
            int round = START;
            for (uint32_t i = 0; i < BANDS; i++) {
                const uint32_t y = way[i];
                if (!y) {
                    continue;
                }
                uint32_t a = take16(n, g_list + list_of(y, round, s, had[i]) * 16u), minus = 0;
                if (y > 7u && a > 1u) {
                    a = 1u << (a - 1u) | plain(n, a - 1u);
                }
                if (a) {
                    minus = plain(n, 1);
                    if (a > most[i]) {
                        most[i] = (uint16_t)a;
                        had[i] = (uint8_t)had_next(y, a);
                    }
                }
                put_number(&o, y, a, minus);
                round = round_next(round, y, a);
            }
        }
    }
    if (n->short_ || !put_end(&o)) {
        return false;
    }
    memset(o.p, 0, (size_t)(r->frame + w->frame - o.p));
    return true;
}

static uint32_t u32_at(const uint8_t *b)
{
    return b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}

bool hcz_unpack(HczRoom *r, uint8_t *out, uint32_t n, const uint8_t *in, uint32_t m)
{
    if (!g_list || m < HEAD || in[0] != HCZ_MARK || n > HCZ_PIECE) {
        return false;
    }
    const uint32_t waves = in[1], parts = in[2] | (uint32_t)in[3] << 8, head = HEAD + WAVE_BYTES * waves + PART_BYTES * parts + 12u;
    if (m < head) {
        return false;
    }
    const uint32_t words = u32_at(in + head - 12u);
    if (words > m - head || (words & 1u)) {
        return false;
    }
    In i = {u32_at(in + head - 8u), u32_at(in + head - 4u), in + head, in + head + words, 0, 0, in + head + words, in + m, 0};
    uint32_t at = 0;
    r->c.there = 0;
    for (uint32_t k = 0; k < parts; k++) {
        const uint8_t *const p = in + HEAD + WAVE_BYTES * waves + PART_BYTES * k;
        const uint32_t bytes = p[1] | (uint32_t)p[2] << 8 | (uint32_t)p[3] << 16;
        if (bytes > n - at) {
            return false;
        }
        if (p[0] == 0xFFu) {
            for (uint32_t j = 0; j < bytes; j++) {
                out[at + j] = (uint8_t)plain(&i, 8);
            }
        } else {
            if (p[0] >= waves) {
                return false;
            }
            const uint8_t *const q = in + HEAD + WAVE_BYTES * p[0];
            const HczWave w = {(uint64_t)u32_at(q) | (uint64_t)u32_at(q + 4) << 32, (uint16_t)(q[8] | q[9] << 8), q[10], q[11]};
            if (w.frame < 256u || w.frame > HCZ_FRAME || w.channels - 1u > 1u || bytes % w.frame) {
                return false;
            }
            cipher(&r->c, w.key, w.cipher);
            bool fresh = true;
            uint32_t now = 0;
            for (uint32_t f = 0; f < bytes; f += w.frame) {
                uint8_t *const o = out + at + f;
                const uint32_t kind = take(&i, g_kind);
                if (kind == 2u && f) {
                    memcpy(o, o - w.frame, w.frame);
                } else if (kind == 1u) {
                    for (uint32_t j = 0; j < w.frame; j++) {
                        o[j] = (uint8_t)plain(&i, 8);
                    }
                    fresh = true;
                } else {
                    if (kind || !frame_open(r, &i, &w, now, fresh)) {
                        return false;
                    }
                    for (uint32_t j = 0; j < w.frame - 2u; j++) {
                        o[j] = r->c.lock[r->frame[j]];
                    }
                    const uint32_t c = crc(o, w.frame - 2u);
                    o[w.frame - 2u] = (uint8_t)(c >> 8);
                    o[w.frame - 1u] = (uint8_t)c;
                    now ^= 1u;
                    fresh = false;
                }
                if (i.short_) {
                    return false;
                }
            }
        }
        at += bytes;
    }
    return at == n && !i.short_ && i.a == LOW && i.b == LOW && i.w == i.w_end;
}

/* --- packing --- */

typedef struct {
    const uint8_t *b;
    uint32_t at, end; /* in bits */
} Look;

static uint32_t look(Look *l, uint32_t bits)
{
    uint32_t v = 0;
    for (uint32_t i = 0; i < bits; i++, l->at++) {
        v = v << 1 | (l->at < l->end ? l->b[l->at >> 3] >> (7u - (l->at & 7u)) & 1u : 0u);
    }
    return v;
}

typedef struct {
    HczRoom *r;
    uint32_t syms;
    Out o;
    bool full;
} Pack;

static inline void give(Pack *p, const uint16_t *c, uint32_t k, uint32_t *count)
{
    if (count) {
        count[k]++;
    }
    const uint32_t from = k ? c[k - 1u] : 0u;
    if (p->syms >= SYMBOLS || c[k] == from) { /* (an answer that was never seen has no share) */
        p->full = true;
        return;
    }
    p->r->sym[p->syms++] = from << 16 | (c[k] - from);
}

/* The frame's numbers out of its open bytes; false: it is not written as every other. */
static bool frame_read(HczRoom *r, const HczWave *w, uint32_t now, uint32_t *noise, uint32_t step[2])
{
    Look l = {r->frame, 0, (w->frame - 2u) * 8u};
    if (look(&l, 16) != 0xFFFFu) {
        return false;
    }
    *noise = look(&l, 16);
    for (uint32_t c = 0; c < w->channels; c++) {
        uint8_t *const v = r->loud[now][c];
        step[c] = look(&l, 3);
        if (!step[c]) {
            memset(v, 0, BANDS);
        }
        for (uint32_t i = 0; step[c] && i < BANDS; i++) {
            if (step[c] >= 6u || i == 0) {
                v[i] = (uint8_t)look(&l, 6);
            } else {
                const uint32_t all = (1u << step[c]) - 1u, d = look(&l, step[c]);
                v[i] = (uint8_t)((d == all ? look(&l, 6) : v[i - 1] + d - (all >> 1)) & 63u);
            }
        }
        ways(r->way[c], v, ((*noise >> 7) << 8) - (*noise & 127u));
    }
    for (uint32_t s = 0; s < PARTS_OF; s++) {
        for (uint32_t c = 0; c < w->channels; c++) {
            for (uint32_t i = 0; i < BANDS; i++) {
                const uint32_t y = r->way[c][i];
                int q = 0;
                if (y > 7u) {
                    const uint32_t v = look(&l, y - 3u);
                    q = v & 1u ? -(int)(v >> 1) : (int)(v >> 1);
                    l.at -= v < 2u;
                } else if (y) {
                    const uint32_t v = look(&l, k_look[y]);
                    q = k_number[y][v];
                    l.at -= k_look[y] - k_length[y][v];
                }
                r->q[s][c][i] = (int16_t)q;
            }
        }
    }
    return l.at <= l.end;
}

static void frame_pack(Pack *p, const HczWave *w, uint32_t now, bool fresh, uint32_t noise, const uint32_t step[2])
{
    HczRoom *const r = p->r;
    HczCount *const n = g_hcz_count;
    put(&p->o, noise, 16);
    for (uint32_t c = 0; c < w->channels; c++) {
        const uint8_t *const v = r->loud[now][c], *const b = r->loud[now ^ 1u][c];
        give(p, g_step, step[c], n ? n->step : NULL);
        int miss = 6;
        for (uint32_t i = 0; step[c] && i < BANDS; i++) {
            const uint32_t list = loud_list(v, i, miss);
            const int g = loud_guess(v, b, i, fresh), d = v[i] - g;
            const uint32_t a = d > 0 ? 2u * (uint32_t)d - 1u : 2u * (uint32_t)-d, k = a < HCZ_LOUDS - 1u ? a : HCZ_LOUDS - 1u;
            give(p, g_loud + list * HCZ_LOUDS, k, n ? n->loud[list] : NULL);
            if (k == HCZ_LOUDS - 1u) {
                put(&p->o, v[i], 6);
            }
            miss = loud_missed(miss, d);
        }
        memset(r->had[c], 0, BANDS);
        memset(r->most[c], 0, sizeof(r->most[c]));
    }
    for (uint32_t s = 0; s < PARTS_OF; s++) {
        for (uint32_t c = 0; c < w->channels; c++) {
            int round = START;
            for (uint32_t i = 0; i < BANDS; i++) {
                const uint32_t y = r->way[c][i];
                if (!y) {
                    continue;
                }
                const int q = r->q[s][c][i];
                const uint32_t a = (uint32_t)(q < 0 ? -q : q), list = list_of(y, round, s, r->had[c][i]);
                uint32_t k = a;
                if (y > 7u) {
                    k = g_long[a & 2047u];
                }
                give(p, g_list + list * 16u, k, n ? n->lists[list] : NULL);
                if (y > 7u && k > 1u) {
                    put(&p->o, a & ((1u << (k - 1u)) - 1u), k - 1u);
                }
                if (a) {
                    put(&p->o, q < 0, 1);
                    if (a > r->most[c][i]) {
                        r->most[c][i] = (uint16_t)a;
                        r->had[c][i] = (uint8_t)had_next(y, a);
                    }
                }
                round = round_next(round, y, a);
            }
        }
    }
}

/* Whether the numbers, written again, give these very bytes. */
static bool frame_same(HczRoom *r, const HczWave *w, uint32_t now, uint32_t noise, const uint32_t step[2])
{
    Out o = {r->before, r->before + w->frame - 2u, 0, 0, false};
    put(&o, 0xFFFF, 16);
    put(&o, noise, 16);
    for (uint32_t c = 0; c < w->channels; c++) {
        const uint8_t *const v = r->loud[now][c];
        put(&o, step[c], 3);
        for (uint32_t i = 0; step[c] && i < BANDS; i++) {
            const int all = (1 << step[c]) - 1, d = i ? v[i] - v[i - 1] + (all >> 1) : 0;
            if (step[c] >= 6u || i == 0) {
                put(&o, v[i], 6);
            } else if (d >= 0 && d < all) {
                put(&o, (uint32_t)d, step[c]);
            } else {
                put(&o, (uint32_t)all, step[c]);
                put(&o, v[i], 6);
            }
        }
    }
    for (uint32_t s = 0; s < PARTS_OF; s++) {
        for (uint32_t c = 0; c < w->channels; c++) {
            for (uint32_t i = 0; i < BANDS; i++) {
                const int q = r->q[s][c][i];
                if (r->way[c][i]) {
                    put_number(&o, r->way[c][i], (uint32_t)(q < 0 ? -q : q), q < 0);
                }
            }
        }
    }
    if (!put_end(&o)) {
        return false;
    }
    memset(o.p, 0, (size_t)(r->before + w->frame - o.p));
    return memcmp(r->before, r->frame, w->frame - 2u) == 0;
}

uint32_t hcz_pack(HczRoom *r, const uint8_t *b, uint32_t n, const HczPart *part, uint32_t parts, const HczWave *wave, uint32_t waves, uint8_t *out, uint32_t room)
{
    const uint32_t head = HEAD + WAVE_BYTES * waves + PART_BYTES * parts + 12u;
    if (!g_list || n > HCZ_PIECE || waves > 254u || parts > 0xFFFFu || room < head) {
        return 0;
    }
    Pack p = {r, 0, {r->bits, r->bits + sizeof(r->bits), 0, 0, false}, false};
    uint32_t at = 0;
    r->c.there = 0;
    out[0] = HCZ_MARK;
    out[1] = (uint8_t)waves;
    out[2] = (uint8_t)parts;
    out[3] = (uint8_t)(parts >> 8);
    for (uint32_t i = 0; i < waves; i++) {
        uint8_t *const q = out + HEAD + WAVE_BYTES * i;
        for (uint32_t k = 0; k < 8u; k++) {
            q[k] = (uint8_t)(wave[i].key >> (8u * k));
        }
        q[8] = (uint8_t)wave[i].frame;
        q[9] = (uint8_t)(wave[i].frame >> 8);
        q[10] = wave[i].channels;
        q[11] = wave[i].cipher;
    }
    for (uint32_t i = 0; i < parts; i++) {
        uint8_t *const q = out + HEAD + WAVE_BYTES * waves + PART_BYTES * i;
        const uint32_t bytes = part[i].bytes;
        if (bytes > n - at || part[i].wave >= (int32_t)waves) {
            return 0;
        }
        q[0] = part[i].wave < 0 ? 0xFFu : (uint8_t)part[i].wave;
        q[1] = (uint8_t)bytes;
        q[2] = (uint8_t)(bytes >> 8);
        q[3] = (uint8_t)(bytes >> 16);
        if (part[i].wave < 0) {
            for (uint32_t k = 0; k < bytes; k++) {
                put(&p.o, b[at + k], 8);
            }
            at += bytes;
            continue;
        }
        const HczWave *const w = &wave[part[i].wave];
        if (w->frame < 256u || w->frame > HCZ_FRAME || w->channels - 1u > 1u || bytes % w->frame) {
            return 0;
        }
        cipher(&r->c, w->key, w->cipher);
        bool fresh = true;
        uint32_t now = 0;
        for (uint32_t f = 0; f < bytes; f += w->frame) {
            const uint8_t *const q0 = b + at + f;
            uint32_t *const kinds = g_hcz_count ? g_hcz_count->kind : NULL;
            if (f && memcmp(q0, q0 - w->frame, w->frame) == 0) {
                give(&p, g_kind, 2, kinds);
                continue;
            }
            for (uint32_t k = 0; k < w->frame; k++) {
                r->frame[k] = r->c.open[q0[k]];
            }
            uint32_t noise = 0, step[2] = {0};
            const uint32_t c = crc(q0, w->frame - 2u);
            if (q0[w->frame - 2u] == (uint8_t)(c >> 8) && q0[w->frame - 1u] == (uint8_t)c && frame_read(r, w, now, &noise, step) && frame_same(r, w, now, noise, step)) {
                give(&p, g_kind, 0, kinds);
                frame_pack(&p, w, now, fresh, noise, step);
                now ^= 1u;
                fresh = false;
            } else {
                give(&p, g_kind, 1, kinds);
                for (uint32_t k = 0; k < w->frame; k++) {
                    put(&p.o, q0[k], 8);
                }
                fresh = true;
            }
            if (p.full || p.o.full) {
                return 0;
            }
        }
        at += bytes;
    }
    if (at != n || p.full || !put_end(&p.o)) {
        return 0;
    }
    /* the symbols from the last one to the first, their words from the end of the room */
    const uint32_t bits = (uint32_t)(p.o.p - r->bits);
    uint8_t *w = out + room;
    uint32_t x[2] = {LOW, LOW};
    for (uint32_t i = p.syms; i-- > 0;) {
        const uint32_t from = r->sym[i] >> 16, f = r->sym[i] & 0xFFFFu, s = i & 1u;
        if (f < ONE && x[s] >= f << 20) { /* (an answer that is certain changes nothing) */
            if (w - 2 < out + head) {
                return 0;
            }
            w -= 2;
            w[0] = (uint8_t)x[s];
            w[1] = (uint8_t)(x[s] >> 8);
            x[s] >>= 16;
        }
        x[s] = ((x[s] / f) << 12) + x[s] % f + from;
    }
    const uint32_t words = (uint32_t)(out + room - w);
    if (head + words + bits > room) {
        return 0;
    }
    memmove(out + head, w, words);
    memcpy(out + head + words, r->bits, bits);
    for (uint32_t k = 0; k < 4u; k++) {
        out[head - 12u + k] = (uint8_t)(words >> (8u * k));
        out[head - 8u + k] = (uint8_t)(x[0] >> (8u * k));
        out[head - 4u + k] = (uint8_t)(x[1] >> (8u * k));
    }
    const uint32_t m = head + words + bits;
    return hcz_unpack(r, r->twice, n, out, m) && memcmp(r->twice, b, n) == 0 ? m : 0;
}

/* --- a wave's head --- */

bool hcz_head(const uint8_t *b, uint32_t n, uint64_t key, uint16_t sub, HczWave *w, uint32_t *head, uint32_t *frames)
{
    const uint32_t hs = n >= 8u ? (uint32_t)b[6] << 8 | b[7] : 0u;
#define TAG(at, a, c, d, e) ((at) + 4u <= hs && (b[at] & 0x7Fu) == (a) && (b[(at) + 1u] & 0x7Fu) == (c) && (b[(at) + 2u] & 0x7Fu) == (d) && (b[(at) + 3u] & 0x7Fu) == (e))
    if (n < 64u || hs < 48u || hs > n || !TAG(0u, 'H', 'C', 'A', 0) || b[4] != 3 || b[5] != 0 || crc(b, hs) != 0 || !TAG(8u, 'f', 'm', 't', 0) || !TAG(24u, 'c', 'o', 'm', 'p')) {
        return false;
    }
    w->channels = b[12];
    *frames = (uint32_t)b[16] << 24 | (uint32_t)b[17] << 16 | (uint32_t)b[18] << 8 | b[19];
    const uint8_t *const c = b + 28; /* the frame's length (2), least, most, tracks, order, all bands, those of each channel, those of both, bands in a group, one more way of two channels */
    w->frame = (uint16_t)(c[0] << 8 | c[1]);
    if (w->channels - 1u > 1u || w->frame < 256u || w->frame > HCZ_FRAME || c[2] != 0 || c[3] != 15 || c[4] != 1 || c[6] != BANDS || c[7] != BANDS || c[8] != 0 || c[9] != 0 || c[10] != 0) {
        return false;
    }
    w->cipher = 0;
    for (uint32_t at = 40; at + 6u <= hs;) {
        if (TAG(at, 'l', 'o', 'o', 'p')) {
            at += 16u;
        } else if (TAG(at, 'c', 'i', 'p', 'h')) {
            if (b[at + 4u] != 0 || (b[at + 5u] != 0 && b[at + 5u] != 1 && b[at + 5u] != 56)) {
                return false;
            }
            w->cipher = b[at + 5u];
            at += 6u;
        } else if (TAG(at, 'r', 'v', 'a', 0)) {
            at += 8u;
        } else if (TAG(at, 'c', 'o', 'm', 'm')) {
            at += 5u + b[at + 4u];
        } else if (TAG(at, 'p', 'a', 'd', 0)) {
            break;
        } else if (at + 2u == hs || at + 6u > hs) {
            break;
        } else {
            return false; /* something this does not know */
        }
    }
#undef TAG
    w->key = w->cipher != 56u ? 0u : sub ? key * ((uint64_t)sub << 16 | (uint16_t)(~sub + 2)) : key;
    *head = hs;
    return true;
}
