/*
 * P3R fork (7.32), a pose that stays for more than one frame. Part of nvn_dk.c. Service thread.
 *
 * A mesh with bones has two buffers of them, this frame's pose and the last one's, and its velocity is the way between the two. They change places when a new pose comes. The engine makes no new pose in every frame for everybody (far away it leaves frames
 * out: the row Animation, Light), and then nothing changes places: the frame that shows the same pose once more says once more that it came here from the one before. Whoever stands where he was has a motion then that is over, and the picture between two frames
 * has him half way back: for a sixtieth of a second a passer-by, or a head with bones of its own, jumps back.
 *
 * The two buffers of a draw into the velocity buffer are the ones they were in the last frame, in the same order and with the same numbers in the new one: then this pose has been seen, and the draw reads it as the last one's as well. What is left is the way
 * of the thing itself. (Whoever is drawn once more by where his vertices were in the last list, people.h, has it right by himself.)
 *
 * Which of the two is the last one's is not taken on trust: it is the one that holds in a frame what the other held in the frame before. That is counted, and nothing is done until it has been so many times without a contradiction.
 */

#define IDLE_SLOTS 2048u /* a power of two */
#define IDLE_WAYS 4u     /* places a buffer may have: two that are both in use must not push each other out in every frame */
#define IDLE_LOOK 96u    /* bytes: two bones */
#define IDLE_SURE 64u
volatile uint32_t g_o2n_idle_on = 1u; /* a test's switch */
volatile uint32_t g_o2n_idle_n[6];    /* draws looked at; whose pose had been seen, and changed for it; the last one's is the first texture, the second; numbers that cannot be read; not two buffers alike */
static struct {
    uint64_t at, beside;              /* the buffer, the other one of the draw */
    uint64_t look[2][IDLE_LOOK / 8u]; /* its first numbers: this frame's (or the last one's it was in), the ones before */
    uint32_t present, before;         /* the presents of the two, + 1; 0: none */
    uint64_t before_beside;
    uint8_t role, before_role;        /* 0 the first texture, 1 the second */
} g_idle[IDLE_SLOTS];

static uint32_t idle_slot(uint64_t at)
{
    const uint32_t i = (uint32_t)((at >> 4) * 0x9E3779B97F4A7C15ull >> 53);
    uint32_t old = i;
    for (uint32_t k = 0; k < IDLE_WAYS; k++) {
        const uint32_t j = (i + k) % IDLE_SLOTS;
        if (g_idle[j].at == at) {
            return j;
        }
        old = g_idle[j].present < g_idle[old].present ? j : old;
    }
    return old;
}

/* The buffer in this frame, read once; true: it was in the last one too, and .look[1] is what it held then. */
static bool idle_read(uint64_t at, uint64_t beside, uint8_t role, uint32_t size, uint32_t *slot, bool *ok)
{
    const uint32_t i = idle_slot(at), now = (uint32_t)g_presents_seen + 1u;
    __typeof__(g_idle[0]) *const e = &g_idle[i];
    *slot = i;
    if (e->at == at && e->present == now && e->beside == beside && e->role == role) { /* another part of the same mesh */
        *ok = true;
        return e->before + 1u == now;
    }
    const uint32_t n = size < IDLE_LOOK ? size : IDLE_LOOK;
    const uint8_t *const p = skin_cpu(at, n);
    *ok = p != NULL;
    if (!p) {
        e->at = 0;
        return false;
    }
    if (e->at == at && e->present != now) {
        memcpy(e->look[1], e->look[0], sizeof(e->look[1]));
        e->before = e->present;
        e->before_beside = e->beside;
        e->before_role = e->role;
    } else {
        e->before = 0;
    }
    e->at = at;
    e->beside = beside;
    e->role = role;
    e->present = now;
    memset(e->look[0], 0, sizeof(e->look[0]));
    memcpy(e->look[0], p, n);
    return e->before && e->before + 1u == now;
}

static void idle_set(NvnReplayState *rs, uint32_t from, uint32_t to)
{
    if (g_idle_from != from || g_idle_to != to) {
        g_idle_from = from;
        g_idle_to = to;
        rs->dirty |= NVN_DIRTY_GFX;
    }
}

/* Before an indexed draw is bound. */
static __attribute__((noinline)) void idle_look(NvnQueueHost *q)
{
    NvnReplayState *const rs = &q->rs;
    if (q != &g_nvn.queues[0]) {
        return;
    }
    const uint32_t from = g_idle_from;
    g_idle_from = 0; /* the handles as the game has them */
    const NvnShader *const v = g_o2n_fg_on && g_o2n_idle_on && pe_pass(rs) ? stage_shader(rs, DkStage_Vertex) : NULL;
    uint64_t at[2] = {0, 0};
    uint32_t hd[2] = {0, 0}, bind[2] = {0, 0}, size[2] = {0, 0}, n = 0;
    for (uint32_t k = 0; v && k < v->nc2tex; k++) {
        const NvnC2Tex *const t = &v->c2tex[k];
        if (t->kind & O2N_PACK_C2_AS_IMAGE) {
            continue;
        }
        const uint32_t h = c2tex_handle(rs, NVN_STAGE_VERTEX, t);
        const NvnRegEntry *const e = (h & 0xFFFFFu) ? nvn_reg_find(false, h & 0xFFFFFu) : NULL;
        const NvnTexHost *const x = e ? nvn_tex_host(e->slot) : NULL;
        if (!x || !x->ok || !x->buffer || x->tbuf_bpp != 16u || !x->gpu || x->width < 3u || x->width % 3u) {
            continue;
        }
        if (n < 2u) {
            at[n] = x->gpu;
            hd[n] = h;
            bind[n] = t->binding;
            size[n] = x->width * 16u;
        }
        n++;
    }
    g_idle_from = from;
    if (n != 2u || size[0] != size[1] || at[0] == at[1]) {
        g_o2n_idle_n[5] += n != 0;
        idle_set(rs, 0, 0);
        return;
    }
    const uint32_t f = bind[0] < bind[1] ? 0u : 1u; /* the first texture */
    uint32_t i[2];
    bool ok[2], was[2];
    g_o2n_idle_n[0]++;
    for (uint32_t k = 0; k < 2u; k++) {
        const uint32_t w = k ? 1u - f : f;
        was[k] = idle_read(at[w], at[1u - w], (uint8_t)k, size[w], &i[k], &ok[k]);
    }
    if (!ok[0] || !ok[1] || i[0] == i[1] || g_idle[i[0]].at != at[f] || g_idle[i[1]].at != at[1u - f]) {
        g_o2n_idle_n[4]++;
        idle_set(rs, 0, 0);
        return;
    }
    for (uint32_t k = 0; k < 2u; k++) { /* it holds what it held as the other one of the two, and the other one something new: it is the last one's */
        const __typeof__(g_idle[0]) *const e = &g_idle[i[k]], *const o = &g_idle[i[1u - k]];
        if (was[k] && e->before_role != k && !memcmp(e->look[0], e->look[1], IDLE_LOOK) && memcmp(o->look[0], e->look[0], IDLE_LOOK)) {
            g_o2n_idle_n[2u + k]++;
        }
    }
    const uint32_t a = g_o2n_idle_n[2], b = g_o2n_idle_n[3];
    const uint32_t last = b >= IDLE_SURE && b / 16u >= a ? 1u : a >= IDLE_SURE && a / 16u >= b ? 0u : 2u;
    bool seen = false;
    if (last < 2u && was[0] && was[1]) {
        const __typeof__(g_idle[0]) *const o = &g_idle[i[last]], *const c = &g_idle[i[1u - last]];
        seen = o->before_role == last && c->before_role == 1u - last && o->before_beside == c->at && c->before_beside == o->at && !memcmp(c->look[0], c->look[1], IDLE_LOOK);
    }
    if (!seen) {
        idle_set(rs, 0, 0);
        return;
    }
    g_o2n_idle_n[1]++;
    const uint32_t l = last ? 1u - f : f;
    idle_set(rs, hd[l], hd[1u - l]);
}
