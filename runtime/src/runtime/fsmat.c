/* fsmat.c (P3R fork, sf307): see fsmat.h */
#include "fsmat.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *p, *end;
} Text;

static void skip_blank(Text *s)
{
    while (s->p < s->end && (*s->p == ' ' || *s->p == '\t')) {
        s->p++;
    }
}

static bool hex(Text *s, uint64_t *out, uint32_t digits)
{
    uint64_t v = 0;
    uint32_t n = 0;
    for (; s->p < s->end && n <= digits; s->p++, n++) {
        const char c = *s->p;
        const uint32_t d = c >= '0' && c <= '9' ? (uint32_t)(c - '0') : c >= 'a' && c <= 'f' ? (uint32_t)(c - 'a') + 10u : 16u;
        if (d > 15u) {
            break;
        }
        v = v << 4 | d;
    }
    *out = v;
    return n && n <= digits;
}

static bool dec(Text *s, uint32_t *out, uint32_t most)
{
    uint32_t v = 0, n = 0;
    for (; s->p < s->end && *s->p >= '0' && *s->p <= '9' && n < 6u; s->p++, n++) {
        v = v * 10u + (uint32_t)(*s->p - '0');
    }
    *out = v;
    return n && v <= most;
}

static bool is(Text *s, char c)
{
    if (s->p < s->end && *s->p == c) {
        s->p++;
        return true;
    }
    return false;
}

/* The shader m's vec4 (slot, vec4) or texture, made if it is not there; false when there is no room. */
static bool vec_at(FsMats *t, FsMat *m, uint32_t slot, uint32_t vec4, uint8_t *at)
{
    for (uint32_t i = 0; i < m->nvec; i++) {
        if (t->vec[m->vec + i].slot == slot && t->vec[m->vec + i].vec4 == vec4) {
            *at = (uint8_t)i;
            return true;
        }
    }
    if (m->nvec == FSMAT_VECS) {
        return false;
    }
    t->vec[t->nvec++] = (FsMatVec){(uint16_t)vec4, (uint8_t)slot};
    m->slots |= (uint16_t)(1u << slot);
    *at = m->nvec++;
    return true;
}

static bool tex_at(FsMats *t, FsMat *m, uint32_t binding, uint8_t *at)
{
    for (uint32_t i = 0; i < m->ntex; i++) {
        if (t->tex[m->tex + i] == binding) {
            *at = (uint8_t)i;
            return true;
        }
    }
    if (m->ntex == FSMAT_TEXS) {
        return false;
    }
    t->tex[t->ntex++] = (uint8_t)binding;
    *at = m->ntex++;
    return true;
}

static bool line(FsMats *t, Text *s)
{
    uint64_t ps, key, want;
    uint32_t al, a, b;
    if (!hex(s, &ps, 16)) {
        return false;
    }
    skip_blank(s);
    if (!hex(s, &key, 16)) {
        return false;
    }
    skip_blank(s);
    if (!dec(s, &al, 7) || !ps || !key) {
        return false;
    }
    FsMat *m = t->nmat ? &t->mat[t->nmat - 1u] : NULL;
    if (!m || m->ps != ps) {
        m = &t->mat[t->nmat++];
        *m = (FsMat){.ps = ps, .row = t->nrow, .vec = t->nvec, .tex = t->ntex};
    }
    if (m->nrow == 255u) {
        return false;
    }
    m->nrow++;
    FsMatRow *r = &t->row[t->nrow++];
    *r = (FsMatRow){.key = key, .test = t->ntest, .al16 = (uint8_t)(al & 1u), .need = (uint8_t)(al >> 1)};
    m->need |= r->need;
    skip_blank(s);
    if (!is(s, '-')) {
        do {
            FsMatTest q = {0, 0, 0, 0};
            if (!dec(s, &a, 15) || !is(s, '.') || !dec(s, &b, 16383) || !is(s, '=') || !vec_at(t, m, a, b / 4u, &q.at)) {
                return false;
            }
            q.comp = (uint8_t)(b & 3u);
            if (is(s, 'i')) { /* (sf332) a whole number */
                if (!dec(s, &q.want, 65535)) {
                    return false;
                }
            } else if (is(s, '1')) {
                q.want = 0x3F800000u;
            } else if (!is(s, '0')) {
                return false;
            }
            t->test[t->ntest++] = q;
            r->ntest++;
        } while (is(s, ','));
    }
    skip_blank(s);
    if (!is(s, '-')) {
        do {
            FsMatTest q = {0, 1, 0, 0};
            if (!dec(s, &a, 63) || !is(s, '=') || !hex(s, &want, 8) || !tex_at(t, m, a, &q.at)) {
                return false;
            }
            q.want = (uint32_t)want;
            t->test[t->ntest++] = q;
            r->ntest++;
        } while (is(s, ','));
    }
    skip_blank(s);
    return r->ntest && r->ntest < 64u && s->p == s->end;
}

static int by_ps(const void *a, const void *b)
{
    const uint64_t x = ((const FsMat *)a)->ps, y = ((const FsMat *)b)->ps;
    return x < y ? -1 : x > y;
}

bool fsmat_parse(FsMats *t, const char *text, size_t n)
{
    memset(t, 0, sizeof(*t));
    /* No more of anything than the text has of what separates them. */
    uint32_t lines = 1, tests = 1;
    for (size_t i = 0; i < n; i++) {
        lines += text[i] == '\n';
        tests += text[i] == '=';
    }
    t->mat = malloc(lines * sizeof(*t->mat));
    t->row = malloc(lines * sizeof(*t->row));
    t->test = malloc(tests * sizeof(*t->test));
    t->vec = malloc(tests * sizeof(*t->vec));
    t->tex = malloc(tests);
    bool ok = t->mat && t->row && t->test && t->vec && t->tex;
    for (size_t i = 0; ok && i < n;) {
        size_t e = i;
        while (e < n && text[e] != '\n') {
            e++;
        }
        Text s = {text + i, text + e};
        i = e + 1u;
        while (s.end > s.p && (s.end[-1] == '\r' || s.end[-1] == ' ' || s.end[-1] == '\t')) {
            s.end--;
        }
        if (s.p != s.end && *s.p != '#') {
            ok = line(t, &s);
        }
    }
    ok = ok && t->nmat;
    if (ok) {
        qsort(t->mat, t->nmat, sizeof(*t->mat), by_ps);
        for (uint32_t i = 1; i < t->nmat; i++) {
            ok = ok && t->mat[i].ps != t->mat[i - 1u].ps; /* a shader's lines were not together */
        }
    }
    if (!ok) {
        fsmat_free(t);
    }
    return ok;
}

void fsmat_free(FsMats *t)
{
    free(t->mat);
    free(t->row);
    free(t->test);
    free(t->vec);
    free(t->tex);
    memset(t, 0, sizeof(*t));
}

const FsMat *fsmat_find(const FsMats *t, uint64_t ps)
{
    uint32_t lo = 0, hi = t->nmat;
    while (lo < hi) {
        const uint32_t m = (lo + hi) / 2u;
        if (t->mat[m].ps < ps) {
            lo = m + 1u;
        } else {
            hi = m;
        }
    }
    return lo < t->nmat && t->mat[lo].ps == ps ? &t->mat[lo] : NULL;
}

int32_t fsmat_pick(const FsMats *t, const FsMat *m, const FsMatDraw *d)
{
    for (uint32_t i = 0; i < m->nrow; i++) {
        const FsMatRow *r = &t->row[m->row + i];
        const FsMatTest *q = &t->test[r->test];
        bool all = (d->al16 || !r->al16) && !(r->need & ~d->have);
        for (uint32_t k = 0; all && k < r->ntest; k++, q++) {
            if (!q->is_tex) {
                all = (d->v_ok >> q->at & 1u) && d->v[q->at][q->comp] == q->want;
            } else if (q->want == 0xFFu) {
                all = (d->x_ok >> q->at & d->x_byte >> q->at & 1u) && (d->x[q->at] & 0xFFu) == 0xFFu;
            } else {
                all = (d->x_ok >> q->at & ~(d->x_byte >> q->at) & 1u) && d->x[q->at] == q->want;
            }
        }
        if (all) {
            return (int32_t)(m->row + i);
        }
    }
    return -1;
}
