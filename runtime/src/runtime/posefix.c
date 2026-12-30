/*
 * P3R fork (sf223), previous_pose: the pose a skinned mesh had in the last picture (o2n/posefix.h). Everything here runs on the engine's render
 * thread. The offsets are those of P3R's build, read off its code (main.elf 0x3aa1340, 0x3aa1520, 0x36dae00, 0x3a97480).
 */

#include <switch.h>

#include <string.h>

#include "o2n/posefix.h"

typedef struct { /* the engine's TArray */
    void *p;
    int32_t n, max;
} Array;

enum { MESH_RENDER = 0x40, MESH_DATA = 0x80, MESH_SPARE = 0x93, MESH_NUMBER = 0x94 }; /* FSkeletalMeshObjectGPUSkin; 0x93 is a hole in it */
enum { DATA_POSE = 0x08, DATA_BEFORE = 0x18, DATA_LOD = 0x28, DATA_SECTIONS = 0x50, DATA_MORPHS = 0x60 }; /* FDynamicSkelMeshObjectDataGPUSkin */
#define LOD_BONES 0x3a0u                                                                                  /* FSkeletalMeshLODRenderData::ActiveBoneIndices */
#define SKIN_BUFFER 0x30u                                                                                 /* FShaderDataType: CurrentBuffer, the two numbers after it */
#define BONES_MAX 2048u

typedef void (*Update)(uint8_t *mesh, void *cache, void *list, uint8_t *data, void *scene, uint32_t frame, uint32_t number);
typedef uint32_t (*Bones)(uint8_t *skin, void *list, const void *pose, const void *map, uint32_t number, uint32_t before, uint32_t level, uint32_t cache);
static Update g_update;
static Bones g_bones;
static bool g_given; /* the update under way hands the last picture's pose along */

volatile uint32_t g_o2n_pose_on = 1, g_o2n_pose_n[POSEN_N];
volatile uint32_t g_o2n_pose_log[O2N_POSE_RING][6], g_o2n_pose_log_n;

typedef float Mat[16]; /* rows; a point is a row in front of it */

/* --- turned at once (sf349t) -------------------------------------------------- */
#define TURN_SLOTS 128u /* a power of two */
#define TURN_BONES 12u
#define TURN_SKINS 24u
#define TURN_FAR 300.0f /* cm in a frame: it was somewhere else */
typedef struct {
    const uint8_t *mesh;
    uint32_t frame, n, skins;
    bool alone; /* its pose by itself has turned, its sections take the pose before for lost */
    float was[TURN_BONES][9], now[TURN_BONES][9];
    uint32_t *skin[TURN_SKINS]; /* the buffer in use, the number before, the number now */
} Turn;
typedef void (*Params)(uint8_t *scene, uint8_t *info, uint8_t *lightmap, float *last, int32_t *capture, uint8_t *moves);
static Turn g_turn[TURN_SLOTS];
static Turn *g_turning; /* of the update under way */
static uint32_t g_turn_frame;
static Params g_params;
static uint32_t g_mesh_at;            /* where a skinned mesh's proxy has its mesh object; 0: not known yet */
static const void *g_mesh_kind[4];    /* the classes of such proxies seen */
volatile uint32_t g_o2n_turn_on = 1u, g_o2n_turn_cos = 342u /* 70 degrees */, g_o2n_turn_n[8];

static uint32_t turn_hash(const uint8_t *mesh)
{
    return (uint32_t)(((uint64_t)(uintptr_t)mesh >> 4) * 0x9E3779B97F4A7C15ull >> 57); /* 7 bits */
}

static Turn *turn_of(const uint8_t *mesh)
{
    for (uint32_t i = 0, h = turn_hash(mesh); i < 8u; i++) {
        Turn *const t = &g_turn[(h + i) & (TURN_SLOTS - 1u)];
        if (t->mesh == mesh && t->frame == g_turn_frame) {
            return t;
        }
    }
    return NULL;
}

static Turn *turn_take(const uint8_t *mesh, uint32_t frame)
{
    g_turn_frame = frame;
    for (uint32_t i = 0, h = turn_hash(mesh); i < 8u; i++) {
        Turn *const t = &g_turn[(h + i) & (TURN_SLOTS - 1u)];
        if (!t->mesh || t->frame != frame || t->mesh == mesh) {
            t->mesh = mesh;
            t->frame = frame;
            t->n = t->skins = 0;
            t->alone = false;
            return t;
        }
    }
    g_o2n_turn_n[5]++;
    return NULL;
}

/* r = the turn of a (three rows of three), then that of m (rows of four). */
static void turn_by(float r[9], const float a[9], const float *m)
{
    for (uint32_t i = 0; i < 3u; i++) {
        for (uint32_t k = 0; k < 3u; k++) {
            r[i * 3u + k] = a[i * 3u] * m[k] + a[i * 3u + 1u] * m[4u + k] + a[i * 3u + 2u] * m[8u + k];
        }
    }
}

/* Whether b faces another way than a by more than the limit; sizes do not count. */
static bool turn_far(const float a[9], const float b[9])
{
    float ab = 0, aa = 0, bb = 0;
    for (uint32_t i = 0; i < 9u; i++) {
        ab += a[i] * b[i];
        aa += a[i] * a[i];
        bb += b[i] * b[i];
    }
    const float least = (2.0f * (float)g_o2n_turn_cos * 0.001f + 1.0f) / 3.0f; /* the trace is 1 + 2 cos, of 3 */
    return aa > 1e-12f && bb > 1e-12f && (ab <= 0.0f || ab * ab < least * least * aa * bb);
}

/* More than half of the bones looked at: with the thing's transforms a frame ago and now, or without (NULL). */
static bool turn_most(const Turn *t, const float *last, const float *now)
{
    uint32_t far_ = 0;
    for (uint32_t i = 0; i < t->n; i++) {
        if (last) {
            float a[9], b[9];
            turn_by(a, t->was[i], last);
            turn_by(b, t->now[i], now);
            far_ += turn_far(a, b);
        } else {
            far_ += turn_far(t->was[i], t->now[i]);
        }
    }
    return far_ * 2u > t->n;
}

/* The pose the last picture had and the one that comes, a dozen of the bones both have. */
static void turn_keep(const uint8_t *mesh, uint32_t frame, const Array *was, const Array *now, const Array *bones)
{
    if (was->n <= 0 || was->n != now->n || bones->n <= 0 || bones->n > (int32_t)BONES_MAX) {
        return;
    }
    Turn *const t = turn_take(mesh, frame);
    if (!t) {
        return;
    }
    const uint16_t *const list = bones->p;
    const uint32_t have = (uint32_t)bones->n, want = have < TURN_BONES ? have : TURN_BONES;
    for (uint32_t i = 0; i < want; i++) {
        const uint32_t b = list[(2u * i + 1u) * have / (2u * want)];
        if ((int32_t)b < was->n) {
            const float *const x = ((const Mat *)was->p)[b], *const y = ((const Mat *)now->p)[b];
            for (uint32_t k = 0; k < 9u; k++) {
                t->was[t->n][k] = x[k / 3u * 4u + k % 3u];
                t->now[t->n][k] = y[k / 3u * 4u + k % 3u];
            }
            t->n++;
        }
    }
    t->alone = t->n && turn_most(t, NULL, NULL);
    g_o2n_turn_n[0]++;
    g_turning = t;
}

/* Every section written in this update: the pose before is lost (two numbers apart: the engine takes the new one twice), or it is not. */
static void turn_sections(Turn *t, bool lost)
{
    for (uint32_t i = 0; i < t->skins; i++) {
        t->skin[i][1] = t->skin[i][2] - (lost ? 2u : 1u);
    }
}

/* The pose kept for this thing's mesh in this frame, or NULL. */
static Turn *turn_find(const uint8_t *proxy)
{
    const void *const kind = *(const void *const *)proxy;
    const uint32_t at = __atomic_load_n(&g_mesh_at, __ATOMIC_RELAXED);
    for (uint32_t i = 0; at && i < 4u && g_mesh_kind[i]; i++) {
        if (g_mesh_kind[i] == kind) {
            return turn_of(*(const uint8_t *const *)(proxy + at));
        }
    }
    /* Not one of the classes known: is it a skinned mesh's? Nothing is read past the page the thing begins in. */
    for (uint32_t o = at ? at : 0x180u; o < (at ? at + 8u : 0x300u); o += 8u) {
        if (((uintptr_t)proxy + o + 7u) >> 12 != (uintptr_t)proxy >> 12) {
            break;
        }
        Turn *const t = turn_of(*(const uint8_t *const *)(proxy + o));
        if (t) {
            for (uint32_t i = 0; i < 4u; i++) {
                if (!g_mesh_kind[i]) {
                    g_mesh_kind[i] = kind;
                    break;
                }
            }
            g_o2n_turn_n[6] = o;
            __atomic_store_n(&g_mesh_at, o, __ATOMIC_RELEASE);
            return t;
        }
    }
    return NULL;
}

/* FScene::GetPrimitiveUniformShaderParameters_RenderThread: `last` is the transform the thing had in the last picture. */
static void pose_params(uint8_t *scene, uint8_t *info, uint8_t *lightmap, float *last, int32_t *capture, uint8_t *moves)
{
    g_params(scene, info, lightmap, last, capture, moves);
    if (!*moves || !g_o2n_turn_on) {
        return;
    }
    const uint8_t *const proxy = *(const uint8_t *const *)(info + 8u);
    const float *const now = (const float *)(proxy + 0x70u);
    Turn *const t = turn_find(proxy);
    bool turned;
    if (t && t->n) {
        turned = turn_most(t, last, now);
    } else {
        const float a[9] = {last[0], last[1], last[2], last[4], last[5], last[6], last[8], last[9], last[10]};
        const float b[9] = {now[0], now[1], now[2], now[4], now[5], now[6], now[8], now[9], now[10]};
        turned = turn_far(a, b);
    }
    if (turned) {
        const float x = now[12] - last[12], y = now[13] - last[13], z = now[14] - last[14];
        const bool elsewhere = !(x * x + y * y + z * z < TURN_FAR * TURN_FAR);
        if (g_o2n_turn_on != 2u) {
            memcpy(last, now, (elsewhere ? 16u : 12u) * sizeof(float));
        }
        __atomic_add_fetch(&g_o2n_turn_n[t && t->n ? 2 : 3], 1u, __ATOMIC_RELAXED);
        g_o2n_turn_n[7] += elsewhere;
    } else if (t && t->alone) {
        if (g_o2n_turn_on != 2u) {
            turn_sections(t, false);
        }
        t->alone = false;
        g_o2n_turn_n[4]++;
    }
}

static uint64_t lod_of(uint8_t *mesh, int32_t lod)
{
    const uint64_t *const all = *(const uint64_t *const *)*(void *const *)(mesh + MESH_RENDER);
    return all[lod];
}

/* m = a * the way from c to b (the inverse of c, then b), for matrices without a projection. */
static bool carried(Mat m, const Mat a, const Mat c, const Mat b)
{
    const float x0 = c[5] * c[10] - c[6] * c[9], x1 = c[6] * c[8] - c[4] * c[10], x2 = c[4] * c[9] - c[5] * c[8];
    const float det = c[0] * x0 + c[1] * x1 + c[2] * x2;
    if (!(det > 1e-8f || det < -1e-8f)) {
        return false;
    }
    const float d = 1.0f / det;
    const float i[9] = {x0 * d, (c[2] * c[9] - c[1] * c[10]) * d, (c[1] * c[6] - c[2] * c[5]) * d,
                        x1 * d, (c[0] * c[10] - c[2] * c[8]) * d, (c[2] * c[4] - c[0] * c[6]) * d,
                        x2 * d, (c[1] * c[8] - c[0] * c[9]) * d, (c[0] * c[5] - c[1] * c[4]) * d};
    float w[12]; /* the way: three rows, then the shift */
    for (uint32_t r = 0; r < 3u; r++) {
        for (uint32_t k = 0; k < 3u; k++) {
            w[r * 3u + k] = i[r * 3u] * b[k] + i[r * 3u + 1u] * b[4u + k] + i[r * 3u + 2u] * b[8u + k];
        }
    }
    for (uint32_t k = 0; k < 3u; k++) {
        w[9u + k] = b[12u + k] - (c[12] * w[k] + c[13] * w[3u + k] + c[14] * w[6u + k]);
    }
    for (uint32_t r = 0; r < 4u; r++) {
        const float *const q = a + r * 4u;
        for (uint32_t k = 0; k < 3u; k++) {
            m[r * 4u + k] = q[0] * w[k] + q[1] * w[3u + k] + q[2] * w[6u + k] + (r == 3u ? w[9u + k] : 0.0f);
        }
        m[r * 4u + 3u] = r == 3u ? 1.0f : 0.0f;
    }
    return true;
}

/* The pose before (was) has the bones of the coarser level alone; the others in it are whatever the memory held. A bone that is not there goes with the
   one whose pose now is most like its own: a finger with its hand. How many; -1: this cannot be told. */
static int32_t fill_in(const Array *was, const Array *now, const Array *had, const Array *want)
{
    static uint64_t in[BONES_MAX / 64u];
    if (now->n > (int32_t)BONES_MAX || had->n <= 0 || had->n > (int32_t)BONES_MAX || want->n > (int32_t)BONES_MAX) {
        return -1;
    }
    memset(in, 0, sizeof(in));
    const uint16_t *const h = had->p, *const q = want->p;
    for (int32_t i = 0; i < had->n; i++) {
        if (h[i] < now->n) {
            in[h[i] >> 6] |= 1ull << (h[i] & 63u);
        }
    }
    Mat *const old = was->p;
    const Mat *const cur = now->p;
    int32_t made = 0;
    for (int32_t i = 0; i < want->n; i++) {
        const uint32_t b = q[i];
        if ((int32_t)b >= now->n || (in[b >> 6] >> (b & 63u) & 1u)) {
            continue;
        }
        float best = 1e30f;
        int32_t with = -1;
        for (int32_t k = 0; k < had->n; k++) {
            if (h[k] >= now->n) {
                continue;
            }
            const float *const x = cur[b], *const y = cur[h[k]];
            float turn = 0, shift = 0;
            for (uint32_t r = 0; r < 3u; r++) {
                for (uint32_t c = 0; c < 3u; c++) {
                    const float e = x[r * 4u + c] - y[r * 4u + c];
                    turn += e * e;
                }
                const float e = x[12u + r] - y[12u + r];
                shift += e * e;
            }
            const float off = turn * 900.0f + shift; /* 30 cm away from the bone */
            if (off < best) {
                best = off;
                with = h[k];
            }
        }
        if (with < 0 || !carried(old[b], cur[b], cur[with], ((const Mat *)old)[with])) {
            memcpy(old[b], cur[b], sizeof(Mat));
        }
        made++;
    }
    return made;
}

static bool same_sections(const uint8_t *a, const uint8_t *b)
{
    const bool ma = *(const int32_t *)(a + DATA_MORPHS) > 0, mb = *(const int32_t *)(b + DATA_MORPHS) > 0;
    if (ma != mb || !ma) {
        return ma == mb;
    }
    const Array *const x = (const Array *)(a + DATA_SECTIONS), *const y = (const Array *)(b + DATA_SECTIONS);
    return x->n == y->n && (x->n <= 0 || !memcmp(x->p, y->p, (size_t)x->n * 4u));
}

/* The hole in the mesh holds a byte of the frame's number: whoever comes back into sight after 257 frames, 513 and so on looks as if he had been there in the last one, and got the pose of seconds ago for it. So the whole number stands here as well.
   (Where another mesh has taken the place, the byte decides alone, as before.) */
#define WHEN_SLOTS 1024u /* a power of two */
static struct {
    const uint8_t *mesh;
    uint32_t frame;
} g_when[WHEN_SLOTS];

static bool long_ago(const uint8_t *mesh, uint32_t frame)
{
    const uint32_t h = (uint32_t)(((uint64_t)(uintptr_t)mesh >> 4) * 0x9E3779B97F4A7C15ull >> 54); /* 10 bits */
    const bool is = g_when[h].mesh == mesh && frame - g_when[h].frame > 200u;
    g_when[h].mesh = mesh;
    g_when[h].frame = frame;
    return is;
}

static void pose_update(uint8_t *mesh, void *cache, void *list, uint8_t *data, void *scene, uint32_t frame, uint32_t number)
{
    uint8_t *const last = *(uint8_t **)(mesh + MESH_DATA);
    g_given = false;
    g_turning = NULL;
    g_o2n_pose_n[POSEN_SEEN]++;
    const uint8_t since = long_ago(mesh, frame) ? 0xFFu : (uint8_t)(frame - mesh[MESH_SPARE]);
    if (last && since > 1u && since < 200u) {
        g_o2n_pose_n[POSEN_GAPS]++;
        g_o2n_pose_n[POSEN_MISSED] += since - 1u;
    }
    if (last && data && last != data) {
        Array *const was = (Array *)(last + DATA_POSE), *const now = (Array *)(data + DATA_POSE), *const before = (Array *)(data + DATA_BEFORE);
        const int32_t l0 = *(const int32_t *)(last + DATA_LOD), l1 = *(const int32_t *)(data + DATA_LOD);
        if (g_params && g_o2n_turn_on && since == 1u && l0 >= 0 && l1 >= 0) {
            turn_keep(mesh, frame, was, now, (const Array *)(uintptr_t)(lod_of(mesh, l0 > l1 ? l0 : l1) + LOD_BONES)); /* the coarser level's bones: both poses have them */
        }
        const uint32_t grew = number - *(const uint32_t *)(mesh + MESH_NUMBER);
        const uint32_t what = (grew > 1u ? 1u << POSEN_JUMP : 0u) | (grew == 0u ? 1u << POSEN_SAME : 0u) | (l0 != l1 ? 1u << POSEN_LOD : 0u) |
                              (l1 < l0 ? 1u << POSEN_FINER : 0u) | (same_sections(last, data) ? 0u : 1u << POSEN_MORPH) |
                              (mesh[MESH_SPARE] == (uint8_t)frame ? 1u << POSEN_TWICE : 0u);
        if (what) {
            for (uint32_t i = POSEN_JUMP; i <= POSEN_TWICE; i++) {
                g_o2n_pose_n[i] += what >> i & 1u;
            }
            int32_t made = 0;
            /* Only from one frame to the next. Two updates for one frame: the engine's way. Frames without one in between (sf226): the mesh was out of sight,
               there is no last picture of it, and all it did meanwhile would count as one frame's motion. */
            if (g_o2n_pose_on && since == 1u && was->n > 0 && was->n == now->n && before->n == 0 && l0 >= 0 && l1 >= 0) {
                if (l1 < l0) {
                    made = fill_in(was, now, (const Array *)(uintptr_t)(lod_of(mesh, l0) + LOD_BONES), (const Array *)(uintptr_t)(lod_of(mesh, l1) + LOD_BONES));
                }
                if (made >= 0) {
                    const Array t = *before;
                    *before = *was;
                    *was = t;
                    g_given = true;
                    g_o2n_pose_n[POSEN_GIVEN]++;
                    g_o2n_pose_n[POSEN_BONES] += (uint32_t)made;
                }
            }
            const uint32_t k = g_o2n_pose_log_n;
            volatile uint32_t *const l = g_o2n_pose_log[k % O2N_POSE_RING];
            l[0] = frame;
            l[1] = (uint32_t)(uintptr_t)mesh;
            l[2] = (what & 0xFFu) | (uint32_t)(l0 & 0xFF) << 8 | (uint32_t)(l1 & 0xFF) << 16 | (g_given ? 1u << 24 : 0u);
            l[3] = grew;
            l[4] = (uint32_t)now->n;
            l[5] = (uint32_t)made;
            __atomic_store_n(&g_o2n_pose_log_n, k + 1u, __ATOMIC_RELEASE);
        }
    }
    mesh[MESH_SPARE] = (uint8_t)frame;
    g_update(mesh, cache, list, data, scene, frame, number);
    if (g_turning && g_turning->alone) {
        if (g_o2n_turn_on != 2u) {
            turn_sections(g_turning, true);
        }
        g_o2n_turn_n[1]++;
    }
    g_turning = NULL;
    g_given = false;
}

/* The engine writes the pose before into the other one of a section's two buffers, if the section's numbers say that it is one behind. */
static uint32_t pose_bones(uint8_t *skin, void *list, const void *pose, const void *map, uint32_t number, uint32_t before, uint32_t level, uint32_t cache)
{
    if (g_given && (before & 1u)) {
        uint32_t *const s = (uint32_t *)(skin + SKIN_BUFFER); /* the buffer in use, the number before, the number now */
        if (s[2] != number) {
            s[0] = 1u - s[0];
            s[2] = number;
        }
        s[1] = number - 1u;
    }
    const uint32_t r = g_bones(skin, list, pose, map, number, before, level, cache);
    if (g_turning && !(before & 1u) && g_turning->skins < TURN_SKINS) {
        g_turning->skin[g_turning->skins++] = (uint32_t *)(skin + SKIN_BUFFER);
    }
    return r;
}

uint64_t o2n_pose_target(void)
{
    return (uint64_t)(uintptr_t)pose_update;
}

uint64_t o2n_pose_bones_target(void)
{
    return (uint64_t)(uintptr_t)pose_bones;
}

uint64_t o2n_pose_params_target(void)
{
    return (uint64_t)(uintptr_t)pose_params;
}

void o2n_pose_params_ready(uint64_t params_fn)
{
    g_params = (Params)(uintptr_t)params_fn;
}

void o2n_pose_ready(uint64_t update_fn, uint64_t bones_fn)
{
    g_update = (Update)(uintptr_t)update_fn;
    g_bones = (Bones)(uintptr_t)bones_fn;
}
