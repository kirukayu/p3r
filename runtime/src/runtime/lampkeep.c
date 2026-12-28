/* Which lamps' shadow maps still hold their kept map: lampkeep.h. */
#include "lampkeep.h"

#include <string.h>

enum { WHY_NEW, WHY_CHANGED, WHY_UNSOUND, WHY_SPOILED, WHY_WROTE };

void lampkeep_reset(LampKeep *k)
{
    const uint32_t serial = k->serial, epoch = k->epoch; /* marks of before stay different; where they do not, a tile is put back for nothing */
    memset(k, 0, sizeof(*k));
    k->serial = serial;
    k->epoch = epoch + 1u;
    k->cur = -1;
}

static bool same_tex(const LampTex *a, const LampTex *b)
{
    return a->tex == b->tex && a->gen == b->gen && a->lo == b->lo && a->hi == b->hi && a->w == b->w && a->h == b->h && a->layers == b->layers;
}

static bool same_copy(const LampCopy *a, const LampCopy *b)
{
    return same_tex(&a->from, &b->from) && a->handle == b->handle && a->cube == b->cube && !memcmp(a->vp, b->vp, sizeof(a->vp)) &&
           !memcmp(a->words, b->words, sizeof(a->words));
}

static void drop(LampMap *m, uint8_t why)
{
    if (m->valid) {
        m->valid = false;
        m->why = why;
    }
}

static bool over(const LampTex *t, uint64_t lo, uint64_t hi)
{
    return lo < t->hi && t->lo < hi;
}

bool lampkeep_over(const LampKeep *k, uint64_t lo, uint64_t hi)
{
    for (uint32_t i = 0; i < LAMPKEEP_MAPS; i++) {
        const LampMap *m = &k->map[i];
        if (over(&m->to, lo, hi) || over(&m->copy.from, lo, hi)) {
            return true;
        }
    }
    return false;
}

/* but: an entry whose own target this is. */
static void wrote(LampKeep *k, uint64_t lo, uint64_t hi, int32_t but)
{
    for (int32_t i = 0; i < (int32_t)LAMPKEEP_MAPS; i++) {
        LampMap *m = &k->map[i];
        if (m->valid && ((i != but && over(&m->to, lo, hi)) || over(&m->copy.from, lo, hi))) {
            drop(m, WHY_WROTE);
        }
    }
}

void lampkeep_wrote(LampKeep *k, uint64_t lo, uint64_t hi)
{
    if (lo >= hi) {
        return;
    }
    wrote(k, lo, hi, -1);
    if (k->bound.tex && over(&k->bound, lo, hi)) {
        k->fresh = false;
    }
}

void lampkeep_bind(LampKeep *k, uint32_t queue, const LampTex *depth)
{
    k->tick++;
    k->live = k->fresh = false;
    k->held = false; /* the caller has sent it */
    k->cur = -1;
    k->queue = queue;
    if (!depth || !depth->tex) {
        memset(&k->bound, 0, sizeof(k->bound));
        return;
    }
    k->bound = *depth;
    for (int32_t i = 0; i < (int32_t)LAMPKEEP_MAPS; i++) {
        const LampMap *m = &k->map[i];
        if (m->valid && m->queue == queue && same_tex(&m->to, depth)) {
            k->cur = i;
            break;
        }
    }
    wrote(k, depth->lo, depth->hi, k->cur); /* another map over this one's memory, or the kept map itself being drawn */
}

bool lampkeep_clear(LampKeep *k, uint32_t value, bool whole)
{
    LampMap *m = k->cur >= 0 ? &k->map[k->cur] : NULL;
    if (k->held) {
        return false; /* the caller sends what is held before a second one: does not happen */
    }
    if (m && m->valid && whole && value == m->clear) {
        k->held = true;
        return true;
    }
    if (m) {
        drop(m, WHY_CHANGED);
    }
    k->live = false;
    k->fresh = whole;
    k->clear = value;
    return false;
}

void lampkeep_clear_sent(LampKeep *k)
{
    if (k->held) {
        k->held = false;
        k->clear = k->map[k->cur].clear; /* held only with an entry */
        drop(&k->map[k->cur], WHY_CHANGED);
        k->fresh = true;
        k->live = false;
    }
}

static LampMap *room(LampKeep *k)
{
    LampMap *old = &k->map[0];
    for (uint32_t i = 0; i < LAMPKEEP_MAPS; i++) {
        LampMap *m = &k->map[i];
        if (m->to.tex == k->bound.tex) {
            return m; /* its own from before */
        }
        if ((!m->valid && old->valid) || (m->valid == old->valid && m->used < old->used)) {
            old = m;
        }
    }
    return old;
}

LampDo lampkeep_copy(LampKeep *k, const LampCopy *c)
{
    LampDo d = {0};
    LampMap *m = k->cur >= 0 ? &k->map[k->cur] : NULL;
    k->st.copies++;
    if (!k->bound.tex) {
        return d;
    }
    if (m && m->valid && c->sound && same_copy(&m->copy, c)) {
        /* Outside the viewport nothing was drawn since the clear that made this entry, in it only marked tiles are not the kept map's. The clear and the copy would write what is
           there; the tiles are put back. */
        d.tiles = true;
        d.was = m->now;
        k->st.tiles++;
        k->st.held += k->held;
        k->held = false;
    } else {
        if (m && m->valid) {
            drop(m, WHY_CHANGED);
        }
        d.clear = k->held;
        if (k->held) {
            k->held = false;
            k->fresh = true;
            k->clear = m->clear;
        }
        m = room(k);
        const uint8_t why = m->to.tex == k->bound.tex && !m->valid ? m->why : WHY_NEW;
        k->st.fresh += why == WHY_NEW;
        k->st.changed += why == WHY_CHANGED;
        k->st.unsound += why == WHY_UNSOUND;
        k->st.spoiled += why == WHY_SPOILED;
        k->st.wrote += why == WHY_WROTE;
        const bool all = c->vp[0] == 0 && c->vp[1] == 0 && c->vp[2] == k->bound.w && c->vp[3] == k->bound.h && (c->cube ? k->bound.layers == 6u : k->bound.layers <= 1u);
        k->epoch += !same_tex(&m->to, &k->bound) || !same_tex(&m->copy.from, &c->from);
        m->to = k->bound;
        m->copy = *c;
        m->queue = k->queue;
        m->clear = k->fresh ? k->clear : 0x7FC00000u; /* no clear before it: no clear will be held for it */
        m->valid = c->sound && (k->fresh || all) && !over(&c->from, k->bound.lo, k->bound.hi);
        m->why = WHY_UNSOUND;
        k->cur = (int32_t)(m - k->map);
    }
    /* The marks of all regions are behind one barrier: the first lamp of a frame asks for it, the others find theirs seen already (each lamp waited for the one before it
       otherwise). A region that goes to another copy asks too: a store of the old pass may not land on one of the new. */
    d.barrier = m->marked;
    for (uint32_t i = 0; d.barrier && i < LAMPKEEP_MAPS; i++) {
        k->map[i].marked = false;
    }
    k->fresh = false;
    k->live = m->valid;
    m->now = ++k->serial;
    m->used = k->tick;
    d.map = (uint32_t)(m - k->map);
    d.now = m->now;
    return d;
}

void lampkeep_copy_lost(LampKeep *k)
{
    if (k->cur >= 0) {
        drop(&k->map[k->cur], WHY_UNSOUND);
    }
    k->live = false;
}

void lampkeep_draw(LampKeep *k, bool marked)
{
    k->fresh = false;
    if (k->cur < 0) {
        return;
    }
    k->st.casters += k->live;
    if (marked && k->live) {
        k->map[k->cur].marked = true;
        return;
    }
    k->st.bare += k->live;
    drop(&k->map[k->cur], WHY_SPOILED);
}
