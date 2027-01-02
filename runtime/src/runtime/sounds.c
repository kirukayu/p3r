/* P3R fork (7.32): sounds of mods in the place of the game's. See o2n/sounds.h. The game's threads and the sound engine's own: no libc, no heap, no thread storage; the card only through romfs_io.c. */
#include "o2n/sounds.h"

#include <switch.h>

#include "o2n/log.h"
#include "o2n/util.h"

/* What is playing, as the engine (CRI Atom 2.22) keeps it: one record for each cue that was started, and one below it for each cue it links to. */
#define PB_SIZE 0x118u
#define PB_NODE 0x28u     /* its place in the list of the one above it; the next one's 8 bytes on */
#define PB_NO 0x38u       /* another number each time the record is used */
#define PB_BELOW 0x58u    /* the first of those below it */
#define PB_PLAYER 0x70u
#define PB_VALUES 0x80u
#define PB_ASKED 0x98u    /* the cue was asked for by 1 its number, 2 its name, 3 its place */
#define PB_SHEET 0xA0u
#define PB_CUE 0xA8u
#define PB_DEPTH 0xE0u
#define DEEP 6u

/* A cue has come to a wave: what the engine tells its player, and the wave's line of the cue sheet in it. */
#define EV_SIZE 0x68u
#define EV_WAVE 0x10u
#define EV_PLAYER 0x18u /* the answer */
#define EV_VALUES 0x20u
#define EV_AWB 0x30u
#define EV_LOOP 0x5Cu
#define WV_SIZE 0x40u
#define WV_NO_MEM 0x00u
#define WV_RATE 0x02u
#define WV_CODEC 0x04u /* 0 ADX, 2 HCA */
#define WV_STREAM 0x08u
#define WV_CHANNELS 0x09u
#define WV_LOOP 0x0Au
#define WV_SAMPLES 0x0Cu
#define WV_BEAT 0x28u
#define WV_NO 0x2Eu

#define V_VOLUME 0u
#define V_START 0x78u /* ms */
#define V_END 0x79u   /* ms: when a voice that nobody hears is over */
#define V_NONE 0x7FFFFFFFu

#define PLAYER_ADX 1u
#define PLAYER_HCA 3u

/* The engine's way to files: what the game gives it goes through the engine of the picture; these are the entries used of the table. */
typedef struct {
    int32_t (*exists)(const char *path, int32_t *yes);
    void *remove, *rename;
    int32_t (*open)(const char *path, int32_t mode, int32_t access, void **h);
    int32_t (*close)(void *h);
    int32_t (*size)(void *h, int64_t *n);
    int32_t (*read)(void *h, int64_t at, int64_t n, void *to, int64_t cap);
    int32_t (*read_complete)(void *h, int32_t *yes);
    void *cancel_read;
    int32_t (*read_size)(void *h, int64_t *n);
    void *rest[9];
} FileIo;

typedef int32_t (*Select)(const char *path, int32_t *device, const FileIo **io);

static const O2nSound *g_sound;
static O2nSoundGroup *g_group;
static const O2nRomfsHandle *g_file;
static uint32_t g_sounds, g_groups;
volatile uint32_t g_o2n_snd_n[8];

static void count(uint32_t what, uint32_t n)
{
    __atomic_fetch_add(&g_o2n_snd_n[what], n, __ATOMIC_RELAXED);
}

/* --- the engine's functions ---------------------------------------------- */

static int32_t (*g_cue_play)(void **what);
static int32_t (*g_wave_id)(uint8_t *player, void *awb, uint32_t no);
static void (*g_cue_name)(uint8_t *player, void *sheet, const char *name);
static int32_t (*g_select_io)(Select fn);
static int32_t (*g_hca_head)(void *hca, const uint8_t *a, uint64_t an, const uint8_t *b, uint64_t bn, uint64_t *used);
static void *(*g_sheet_load)(void *data, int32_t size, void *binder, const char *waves, void *work, int32_t work_size);

static void (*g_lock)(void);
static void (*g_unlock)(void);
static const char *(*g_name_of)(const uint8_t *pb);
static const char *(*g_sheet_of)(const uint8_t *pb);
static const char *(*g_sheet_name)(const void *sheet);
static int32_t (*g_cue_info)(const void *sheet, int32_t no, uint8_t *info);
static int32_t (*g_number)(const void *sheet, const char *name);
static int32_t (*g_there)(const void *sheet, const char *name);
static uint32_t (*g_value)(const void *values, uint32_t what);
static void (*g_put)(void *values, uint32_t what, uint32_t v);
static void (*g_put_volume)(void *values, float v);
static int32_t (*g_put_file)(uint8_t *player, void *binder, const char *path);
static void (*g_ask_wave)(uint8_t *player, const void *awb, int32_t no);
static void (*g_ask_format)(uint8_t *player, uint32_t format);
static void (*g_ask_channels)(uint8_t *player, int32_t n);
static void (*g_ask_rate)(uint8_t *player, int32_t hz);
static void (*g_ask_category)(uint8_t *player, uint32_t no);
static void (*g_no_category)(uint8_t *player);
static int32_t (*g_hca_key)(void *hca, const void *table, uint32_t n);
static uint8_t *const *g_all;
static const uint32_t *g_all_n;

static int32_t cue_play(void **what);
static int32_t wave_id(uint8_t *player, void *awb, uint32_t no);
static void cue_name(uint8_t *player, void *sheet, const char *name);
static int32_t cue_info(const void *sheet, int32_t no, uint8_t *info);
static int32_t select_io(Select fn);
static int32_t hca_head(void *hca, const uint8_t *a, uint64_t an, const uint8_t *b, uint64_t bn, uint64_t *used);
static void *sheet_load(void *data, int32_t size, void *binder, const char *waves, void *work, int32_t work_size);

enum { S_PLAY, S_WAVE, S_NAME, S_SELECT, S_HEAD, S_LOAD, S_INFO, S_GET_NAME, S_ID_TO_PB, S_BELOW };

#define USE(f, p) {f, 0, (uint64_t *)(void *)&(p), false}
#define WRAP(f, to, p) {f, 0, (uint64_t *)(void *)&(p), false}
static O2nSoundSym k_sym[] = {
    [S_PLAY] = WRAP("criAtomExCue_Play", cue_play, g_cue_play),
    [S_WAVE] = WRAP("criAtomSoundPlayer_SetWaveId", wave_id, g_wave_id),
    [S_NAME] = WRAP("criAtomExPlayer_SetCueName", cue_name, g_cue_name),
    [S_SELECT] = WRAP("criFs_SetSelectIoCallback", select_io, g_select_io),
    [S_HEAD] = WRAP("HCADecoder_DecodeHeader", hca_head, g_hca_head),
    [S_LOAD] = WRAP("criAtomExAcb_LoadAcbData", sheet_load, g_sheet_load),
    [S_INFO] = WRAP("criAtomExAcb_GetCueInfoById", cue_info, g_cue_info),
    [S_GET_NAME] = USE("criAtomExPlaybackInfo_GetCueName", g_name_of),
    [S_ID_TO_PB] = {"criAtomExPlaybackInfo_PlaybackIdToInfo", 0, NULL, false},
    [S_BELOW] = {"criAtomExPlaybackInfo_AllocateChildInfo", 0, NULL, false},
    USE("criAtomExPlaybackInfo_GetAcbName", g_sheet_of),
    USE("criAtomEx_Lock", g_lock),
    USE("criAtomEx_Unlock", g_unlock),
    USE("criAtomExAcb_GetName", g_sheet_name),
    USE("criAtomExAcb_GetCueIdByName", g_number),
    USE("criAtomExAcb_ExistsName", g_there),
    USE("criAtomParameter2_GetParameterValue", g_value),
    USE("criAtomParameter2_SetParameterUint32", g_put),
    USE("criAtomParameter2_SetAcbVolume", g_put_volume),
    USE("criAtomSoundPlayer_SetFileStringPointer", g_put_file),
    USE("criAtomExPlayer_SetWaveId", g_ask_wave),
    USE("criAtomExPlayer_SetFormat", g_ask_format),
    USE("criAtomExPlayer_SetNumChannels", g_ask_channels),
    USE("criAtomExPlayer_SetSamplingRate", g_ask_rate),
    USE("criAtomExPlayer_SetCategoryById", g_ask_category),
    USE("criAtomExPlayer_UnsetCategory", g_no_category),
    USE("HCADecoder_SetDecryptionTable", g_hca_key),
    {"criatomexplayback_playback_info", 0, (uint64_t *)(void *)&g_all, true},
    {"criatomexplayback_num_playback_info", 0, (uint64_t *)(void *)&g_all_n, true},
};

const O2nSoundSym *o2n_sounds_syms(uint32_t *n)
{
    k_sym[S_PLAY].target = (uint64_t)(uintptr_t)cue_play;
    k_sym[S_WAVE].target = (uint64_t)(uintptr_t)wave_id;
    k_sym[S_NAME].target = (uint64_t)(uintptr_t)cue_name;
    k_sym[S_SELECT].target = (uint64_t)(uintptr_t)select_io;
    k_sym[S_HEAD].target = (uint64_t)(uintptr_t)hca_head;
    k_sym[S_LOAD].target = (uint64_t)(uintptr_t)sheet_load;
    k_sym[S_INFO].target = (uint64_t)(uintptr_t)cue_info;
    *n = sizeof(k_sym) / sizeof(k_sym[0]);
    return k_sym;
}

const char *o2n_sounds_look(const uint8_t *text, uint64_t size, const uint64_t *off)
{
    /* the places the records are read at, as the engine reads them itself */
    static const struct {
        uint8_t sym, at;
        uint32_t word;
        const char *what;
    } k[] = {
        {S_GET_NAME, 0x10, 0xB9409808u, "how a cue was asked for"},           /* ldr w8, [x0, #0x98] */
        {S_GET_NAME, 0x30, 0xF9405260u, "the cue sheet of what plays"},       /* ldr x0, [x19, #0xa0] */
        {S_GET_NAME, 0x68, 0xF9405660u, "the cue of what plays"},             /* ldr x0, [x19, #0xa8] */
        {S_ID_TO_PB, 0x28, 0x5280230Au, "the size of a record of what plays"}, /* mov w10, #0x118 */
        {S_BELOW, 0x24, 0x39438288u, "the depth of what plays"},              /* ldrb w8, [x20, #0xe0] */
        {S_BELOW, 0x3C, 0x9100A268u, "the list of what plays below a cue"},   /* add x8, x19, #0x28 */
        {S_BELOW, 0x50, 0xF9002E88u, "the first that plays below a cue"},     /* str x8, [x20, #0x58] */
        {S_BELOW, 0x98, 0xF9403A88u, "the player of what plays"},             /* ldr x8, [x20, #0x70] */
        {S_PLAY, 0x24, 0xF9400269u, "the sound engine's call for a wave"},    /* ldr x9, [x19] */
    };
    for (uint32_t i = 0; i < sizeof(k) / sizeof(k[0]); i++) {
        const uint64_t p = off[k[i].sym] + k[i].at;
        if (p + 4u > size || o2n_rd32(text + p) != k[i].word) {
            return k[i].what;
        }
    }
    return NULL;
}

/* --- the list ------------------------------------------------------------- */

static uint32_t low(uint8_t c)
{
    return c >= 'A' && c <= 'Z' ? c + 32u : c;
}

static uint64_t mix(uint64_t h, const char *s)
{
    for (; *s; s++) {
        h = (h ^ low((uint8_t)*s)) * 0x100000001B3ull;
    }
    return h;
}

uint64_t o2n_sounds_key(const char *sheet, const char *words, const char *cue, uint32_t cue_len)
{
    uint64_t h = mix(mix(mix(0xCBF29CE484222325ull, sheet), words), "\t");
    for (uint32_t i = 0; i < cue_len && cue[i]; i++) {
        h = (h ^ low((uint8_t)cue[i])) * 0x100000001B3ull;
    }
    return h;
}

void o2n_sounds_set(const O2nSound *s, uint32_t n, O2nSoundGroup *g, uint32_t ng, const O2nRomfsHandle *files)
{
    g_sound = s;
    g_sounds = n;
    g_group = g;
    g_file = files;
    __atomic_store_n(&g_groups, ng, __ATOMIC_RELEASE);
}

static O2nSoundGroup *find(uint64_t key)
{
    uint32_t lo = 0, hi = g_groups;
    while (lo < hi) {
        const uint32_t m = (lo + hi) / 2u;
        if (g_group[m].key < key) {
            lo = m + 1u;
        } else {
            hi = m;
        }
    }
    return lo < g_groups && g_group[lo].key == key ? &g_group[lo] : NULL;
}

/* The game has its voices twice, under the same names: the English ones' waves lie in .../en/. The sheets that were loaded, and whether they are those. */
static struct {
    const void *sheet;
    uint32_t en;
} g_loaded[256];

static void *sheet_load(void *data, int32_t size, void *binder, const char *waves, void *work, int32_t work_size)
{
    void *const sheet = g_sheet_load(data, size, binder, waves, work, work_size);
    bool en = false;
    for (const char *p = waves; p && *p && !en; p++) {
        en = (p[0] == '/' || p[0] == '\\') && low((uint8_t)p[1]) == 'e' && low((uint8_t)p[2]) == 'n' && (p[3] == '/' || p[3] == '\\');
    }
    if (sheet) {
        static uint32_t next;
        uint32_t at = 0;
        while (at < sizeof(g_loaded) / sizeof(g_loaded[0]) && __atomic_load_n(&g_loaded[at].sheet, __ATOMIC_ACQUIRE) != sheet) {
            at++;
        }
        at = at < sizeof(g_loaded) / sizeof(g_loaded[0]) ? at : __atomic_fetch_add(&next, 1u, __ATOMIC_RELAXED) % (sizeof(g_loaded) / sizeof(g_loaded[0]));
        g_loaded[at].en = en;
        __atomic_store_n(&g_loaded[at].sheet, sheet, __ATOMIC_RELEASE);
    }
    return sheet;
}

static const char *words_of(const void *sheet)
{
    for (uint32_t i = 0; i < sizeof(g_loaded) / sizeof(g_loaded[0]); i++) {
        if (__atomic_load_n(&g_loaded[i].sheet, __ATOMIC_ACQUIRE) == sheet) {
            return g_loaded[i].en ? "@en" : "@jp";
        }
    }
    return "";
}

/* A cue's number comes before its name. */
static O2nSoundGroup *of_name(const char *sheet, const char *words, int32_t no, const char *name)
{
    if (no >= 0) {
        char d[12];
        uint32_t i = sizeof(d);
        for (uint32_t v = (uint32_t)no; i && (v || i == sizeof(d)); v /= 10u) {
            d[--i] = (char)('0' + v % 10u);
        }
        O2nSoundGroup *const g = find(o2n_sounds_key(sheet, words, d + i, sizeof(d) - i));
        if (g) {
            return g;
        }
    }
    return name ? find(o2n_sounds_key(sheet, words, name, UINT32_MAX)) : NULL;
}

/* What the sheet's songs are called, by their numbers: "link_07", "link_1101". Returns where the number itself begins. */
static uint32_t song_name(char song[16], int32_t no)
{
    static const char k[] = "link_";
    uint32_t n = 0, d = 10;
    for (; k[n]; n++) {
        song[n] = k[n];
    }
    while (d <= (uint32_t)no / 10u) {
        d *= 10u;
    }
    for (; d; d /= 10u) {
        song[n++] = (char)('0' + (uint32_t)no / d % 10u);
    }
    song[n] = 0;
    return sizeof(k) - 1u;
}

bool o2n_sounds_brought(const char *sheet, int32_t no)
{
    char song[16];
    if (no < 0 || !__atomic_load_n(&g_groups, __ATOMIC_ACQUIRE)) {
        return false;
    }
    song_name(song, no);
    return of_name(sheet, "", no, song) != NULL;
}

/* handle: the sheet itself. What is there for its language comes first. */
static O2nSoundGroup *of_cue(const void *handle, const char *sheet, int32_t no, const char *name)
{
    if (!sheet) {
        return NULL;
    }
    const char *const words = words_of(handle);
    O2nSoundGroup *const g = *words ? of_name(sheet, words, no, name) : NULL;
    return g ? g : of_name(sheet, "", no, name);
}

static uint32_t chance(uint32_t n)
{
    static uint64_t seed;
    seed = (seed ^ armGetSystemTick()) * 0x5851F42D4C957F2Dull + 0x14057B7EF767814Full;
    return (uint32_t)(seed >> 33) % n;
}

/* One of the group: in turn, or by chance and never the same twice running. */
static uint32_t pick(O2nSoundGroup *g)
{
    uint32_t i = 0;
    if (g->n > 1u) {
        if (g->turn) {
            i = g->last == UINT16_MAX ? 0 : (g->last + 1u) % g->n;
        } else {
            i = chance(g->n);
            i = i == g->last ? (i + 1u) % g->n : i;
        }
    }
    g->last = (uint16_t)i;
    return g->first + i;
}

/* The log has every cue once. */
static void heard(O2nSoundGroup *g, const char *sheet, const char *cue, uint32_t no)
{
    if (!g->heard) {
        g->heard = 1;
        O2N_INFO("sounds: %s in %s: sound %u of the mods%s", cue ? cue : "a cue", sheet ? sheet : "?", no, g->n > 1u ? ", one of several" : "");
    }
}

static uint8_t *at(const uint8_t *p, uint32_t off)
{
    return (uint8_t *)(uintptr_t)o2n_rd64(p + off);
}

/* --- battles --------------------------------------------------------------- */

#define NO_SOUND UINT32_MAX
#define SHEET "bgm"

/* What the game keeps of a battle, and a row of its table of battles. */
#define BT_NO 0x298u    /* which battle of the table */
#define BT_FIRST 0x29Cu /* who has the first move: 0 nobody, 1 the enemy, 2 the player */
#define BT_SONG 0x474u  /* the cue asked for last */
#define BT_ROW_SONG 0x16u
#define BT_OVER 1u      /* why the song is asked for: the battle is won */

enum { USUAL, ADVANTAGE, AMBUSH, WON };

static void (*g_battle_song)(uint8_t *battle, uint32_t why);
static const uint8_t *(*g_battle_row)(uint32_t no);

/* Under the sound engine's lock. */
static struct {
    uint64_t cue;         /* its song's, once that has come */
    uint32_t asked, when; /* asked: 1 the game has asked for its song: the next cue of the sheet is that; 2 cue is that */
    uint32_t no, own;     /* the battle; the song the table has for it, 0 none */
    uint32_t theme;       /* the one chosen for it, 0 none: the mod's file and the number */
    uint32_t plays;       /* of the mods' sounds */
} g_battle = {.plays = NO_SOUND};

static const uint32_t k_battle[] = {0x52800348u, 0x5280FB29u, 0x1A881134u, 0x394A7268u}; /* mov w8, #26; mov w9, #2009; csel w20, w9, w8, ne; ldrb w8, [x19, #0x29c] */
#define BT_AT 0x54u

uint64_t o2n_sounds_battle(const uint8_t *text, uint64_t size)
{
    static const struct {
        uint32_t at, word;
    } k[] = {
        {0x00, 0xD503237Fu}, /* pacibsp */
        {0x1C, 0x7100069Fu}, /* cmp w20, #1 */
        {0x28, 0x52800780u}, /* mov w0, #60 */
        {0x2C, 0xB9447668u}, /* ldr w8, [x19, #0x474] */
        {0x64, 0x7100091Fu}, /* cmp w8, #2 */
        {0x80, 0xB9429A60u}, /* ldr w0, [x19, #0x298] */
        {0x88, 0x79402C08u}, /* ldrh w8, [x0, #0x16] */
    };
    uint64_t found = 0;
    const uint32_t *const w = (const uint32_t *)(const void *)text;
    for (uint64_t i = BT_AT / 4u; i + 64u < size / 4u; i++) {
        if (w[i] == k_battle[0] && w[i + 1u] == k_battle[1] && w[i + 2u] == k_battle[2] && w[i + 3u] == k_battle[3]) {
            if (found) {
                return 0;
            }
            found = i * 4u - BT_AT;
        }
    }
    for (uint32_t i = 0; found && i < sizeof(k) / sizeof(k[0]); i++) {
        if (o2n_rd32(text + found + k[i].at) != k[i].word) {
            return 0;
        }
    }
    return found && (o2n_rd32(text + found + 0x84u) & 0xFC000000u) == 0x94000000u ? found : 0; /* bl: the battle's row */
}

static void battle_song(uint8_t *battle, uint32_t why);

uint64_t o2n_sounds_battle_target(void)
{
    return (uint64_t)(uintptr_t)battle_song;
}

void o2n_sounds_battle_ready(const uint8_t *text, uint64_t code, uint64_t off, uint64_t own)
{
    const uint64_t at_bl = off + 0x84u;
    const uint32_t bl = o2n_rd32(text + at_bl);
    g_battle_row = (const uint8_t *(*)(uint32_t))(uintptr_t)(code + at_bl + (uint64_t)((int64_t)((uint64_t)bl << 38) >> 36));
    g_battle_song = (void (*)(uint8_t *, uint32_t))(uintptr_t)own;
}

static bool same(const char *a, const char *b)
{
    while (*a && low((uint8_t)*a) == low((uint8_t)*b)) {
        a++;
        b++;
    }
    return low((uint8_t)*a) == low((uint8_t)*b);
}

bool o2n_sounds_of_battle(const char *sheet, const char *cue)
{
    static const char k[] = "battle ";
    uint32_t i = 0;
    while (k[i] && low((uint8_t)cue[i]) == (uint8_t)k[i]) {
        i++;
    }
    return !k[i] && same(sheet, SHEET);
}

/* The lines for this battle as it stands: the first of their groups; the others of the same key are the ones behind it. */
static O2nSoundGroup *battle_group(uint32_t who)
{
    static const char *const k_when[] = {"usual", "advantage", "ambush", "won"};
    char cue[40];
    uint32_t n = 0;
    const char *const whose = who == 0 ? "any" : who == 1u ? "e" : who == 2u ? "s" : g_battle.own ? "own" : "normal";
    const char *const part[] = {"battle ", whose};
    for (uint32_t i = 0; i < 2u; i++) {
        for (const char *p = part[i]; *p; p++) {
            cue[n++] = *p;
        }
    }
    if (who == 1u || who == 2u) {
        char d[10];
        uint32_t i = 0;
        for (uint32_t v = who == 1u ? g_battle.no : g_battle.own; i < sizeof(d) && (v || !i); v /= 10u) {
            d[i++] = (char)('0' + v % 10u);
        }
        while (i) {
            cue[n++] = d[--i];
        }
    }
    cue[n++] = ' ';
    for (const char *p = k_when[g_battle.when]; *p; p++) {
        cue[n++] = *p;
    }
    return find(o2n_sounds_key(SHEET, "", cue, n));
}

static uint32_t theme_of(const O2nSound *s)
{
    return s->theme ? (uint32_t)s->file << 16 | s->theme : 0;
}

/* One of them: of the battle's theme when it has one, else a theme by chance first. Not the one that was chosen last, when there is another. */
static uint32_t battle_pick(O2nSoundGroup *g)
{
    const O2nSoundGroup *const end = g_group + g_groups;
    const uint64_t key = g->key;
    static uint32_t last_theme, last;
    if (!g_battle.theme) {
        /* the first line of each theme, counted; then the one that is meant */
        uint32_t n = 0, want = 0, theme = 0;
        bool was = false;
        for (uint32_t pass = 0; pass < 2u; pass++) {
            uint32_t seen = 0;
            for (const O2nSoundGroup *k = g; k < end && k->key == key; k++) {
                for (uint32_t i = 0; i < k->n; i++) {
                    const uint32_t t = theme_of(&g_sound[k->first + i]);
                    if (i && t == theme_of(&g_sound[k->first + i - 1u])) {
                        continue; /* a theme's lines stand together */
                    }
                    if (pass && seen == want) {
                        theme = t;
                    }
                    if (!pass) {
                        was = was || (t && t == last_theme);
                    }
                    seen++;
                }
            }
            if (!pass) {
                n = seen;
                want = chance(n);
            } else if (was && n > 1u && theme == last_theme) {
                want = (want + 1u) % n;
                was = false;
                pass = 0; /* once more, for the next one */
            }
        }
        last_theme = g_battle.theme = theme;
    }
    uint32_t n = 0, no = NO_SOUND, theme = g_battle.theme;
    for (uint32_t pass = 0, want = 0; pass < 2u; pass++) {
        uint32_t seen = 0;
        for (const O2nSoundGroup *k = g; k < end && k->key == key; k++) {
            for (uint32_t i = 0; i < k->n; i++) {
                if (theme_of(&g_sound[k->first + i]) == theme) {
                    no = pass && seen == want ? k->first + i : no;
                    seen++;
                }
            }
        }
        if (!pass) {
            n = seen;
            if (n) {
                want = chance(n);
            } else if (theme && g_battle.when == WON) { /* after a battle also what is of no theme */
                theme = 0;
                pass = UINT32_MAX;
            } else {
                return NO_SOUND;
            }
        } else if (n > 1u && no == last) {
            want = (want + 1u) % n;
            last = NO_SOUND;
            pass = 0;
        }
    }
    last = no;
    return no;
}

static uint32_t battle_sound(O2nSoundGroup **group)
{
    for (uint32_t who = 0; who < 4u; who++) {
        O2nSoundGroup *const g = who == 2u && !g_battle.own ? NULL : battle_group(who);
        const uint32_t no = g ? battle_pick(g) : NO_SOUND;
        if (no != NO_SOUND) {
            *group = g;
            return no;
        }
    }
    return NO_SOUND;
}

/* What a cue of the game is to be now, if it is the song of a battle. */
static uint32_t of_battle(const void *sheet, const char *name, O2nSoundGroup **group)
{
    const char *const in = g_battle.asked ? g_sheet_name(sheet) : NULL;
    if (!in || !name || !same(in, SHEET)) {
        return NO_SOUND;
    }
    const uint64_t cue = o2n_sounds_key(in, "", name, UINT32_MAX);
    if (g_battle.asked == 2u && g_battle.cue != cue) { /* another song: the battle's is over */
        g_battle.asked = 0;
        return NO_SOUND;
    }
    g_battle.asked = 2;
    g_battle.cue = cue;
    const uint32_t no = battle_sound(group);
    g_battle.plays = no;
    return no;
}

/* The game wants the song of a battle: at its beginning, and when it is won. */
static void battle_song(uint8_t *battle, uint32_t why)
{
    if (!__atomic_load_n(&g_groups, __ATOMIC_ACQUIRE)) {
        g_battle_song(battle, why);
        return;
    }
    const uint32_t song = o2n_rd32(battle + BT_SONG), no = o2n_rd32(battle + BT_NO);
    const bool over = (why & 0xFFu) == BT_OVER;
    const uint8_t *const row = over ? NULL : g_battle_row(no);
    g_lock();
    const typeof(g_battle) was = g_battle;
    bool on = false;
    if (over) {
        g_battle.when = WON;
        O2nSoundGroup *g = NULL;
        const uint32_t next = battle_sound(&g);
        if (next != NO_SOUND) {
            const O2nSound *const s = &g_sound[next], *const p = g_battle.plays != NO_SOUND ? &g_sound[g_battle.plays] : NULL;
            on = s->how == O2N_SND_ON || (p && s->how == O2N_SND_FILE && p->how == O2N_SND_FILE && s->file == p->file && s->at == p->at);
        }
    } else {
        g_battle.when = battle[BT_FIRST] == 2u ? ADVANTAGE : battle[BT_FIRST] == 1u ? AMBUSH : USUAL;
        g_battle.no = no;
        g_battle.own = row[BT_ROW_SONG] | (uint32_t)row[BT_ROW_SONG + 1u] << 8;
        g_battle.theme = 0;
    }
    g_battle.asked = 1;
    if (on) {
        g_battle = was;
    }
    g_unlock();
    if (on) {
        return;
    }
    g_battle_song(battle, why);
    if (o2n_rd32(battle + BT_SONG) == song) { /* it plays already */
        g_lock();
        g_battle = was;
        g_unlock();
    }
}

/* --- a cue that has come to its wave -------------------------------------- */

/* The record a cue's link was started from. */
static uint8_t *above(const uint8_t *pb)
{
    uint8_t *const all = *g_all;
    const uint32_t n = *g_all_n, depth = pb[PB_DEPTH];
    for (uint32_t i = 0; depth && all && i < n; i++) {
        uint8_t *const p = all + i * PB_SIZE;
        if (p[PB_DEPTH] + 1u != depth || at(p, PB_PLAYER) != at(pb, PB_PLAYER)) {
            continue;
        }
        const uint8_t *k = at(p, PB_BELOW);
        for (uint32_t c = 0; k && c < n; c++) {
            if (k == pb + PB_NODE) {
                return p;
            }
            k = at(k, 8);
        }
    }
    return NULL;
}

/* The cue that was started (the last), and those it has come through. */
static uint32_t way_of(uint8_t *pb, uint8_t *way[DEEP])
{
    uint32_t n = 0;
    for (uint8_t *p = pb; p && n < DEEP; p = above(p)) {
        way[n++] = p;
    }
    return n;
}

/* What a mod has for the cue that was started, or for one it links to. */
static O2nSoundGroup *asked(uint8_t *const way[DEEP], uint32_t n)
{
    while (n--) {
        const uint8_t *const p = way[n];
        const uint32_t how = o2n_rd32(p + PB_ASKED);
        if (how < 1u || how > 3u) {
            continue;
        }
        const char *const name = g_name_of(p);
        O2nSoundGroup *const g = of_cue(at(p, PB_SHEET), g_sheet_of(p), how == 1u ? (int32_t)o2n_rd32(p + PB_CUE) : name ? g_number(at(p, PB_SHEET), name) : -1, name);
        if (g) {
            return g;
        }
    }
    return NULL;
}

/* A file stands for the whole cue: a cue of several waves begins it with its first one, the others are not heard. Those that have begun one. */
static struct {
    const uint8_t *pb;
    uint32_t no;
} g_begun[32];

static bool begun(const uint8_t *top)
{
    const uint32_t no = o2n_rd32(top + PB_NO);
    for (uint32_t i = 0; i < 32u; i++) {
        if (g_begun[i].pb == top && g_begun[i].no == no) {
            return true;
        }
    }
    return false;
}

static void begin(const uint8_t *top)
{
    static uint32_t next;
    g_begun[next].pb = top;
    g_begun[next].no = o2n_rd32(top + PB_NO);
    next = (next + 1u) % 32u;
}

static const uint8_t k_in_cue, k_alone; /* stand for an archive of waves (wave_id) */
static uint32_t (*g_wave)(uint32_t what, uint8_t *ev, uint8_t *pb);

static uint32_t instead(uint8_t *ev, uint8_t *pb, uint32_t no)
{
    const O2nSound *const s = &g_sound[no];
    uint8_t w[WV_SIZE], e[EV_SIZE];
    o2n_memcpy(w, at(ev, EV_WAVE), sizeof(w));
    o2n_memcpy(e, ev, sizeof(e));
    w[WV_NO_MEM] = 0xFF;
    w[WV_NO_MEM + 1u] = 0xFF;
    w[WV_RATE] = (uint8_t)s->rate;
    w[WV_RATE + 1u] = (uint8_t)(s->rate >> 8);
    o2n_wr32(w + WV_CODEC, s->adx ? 0u : 2u);
    w[WV_STREAM] = 1;
    w[WV_CHANNELS] = s->channels;
    w[WV_LOOP] = s->loops ? 2 : 0;
    o2n_wr32(w + WV_SAMPLES, s->samples);
    o2n_wr32(w + WV_BEAT, 0);
    w[WV_NO] = (uint8_t)no;
    w[WV_NO + 1u] = (uint8_t)(no >> 8);
    o2n_wr64(e + EV_WAVE, (uint64_t)(uintptr_t)w);
    o2n_wr64(e + EV_AWB, (uint64_t)(uintptr_t)&k_in_cue);
    o2n_wr32(e + EV_LOOP, 0);
    o2n_wr32(e + EV_LOOP + 4u, 0);
    void *const v = at(ev, EV_VALUES);
    if (v) { /* as the engine works it out: a second more than the wave, from where it begins */
        const uint32_t from = g_value(v, V_START), all = s->samples / s->rate * 1000u + 1000u;
        g_put(v, V_END, s->loops ? V_NONE : from != V_NONE && from < all ? all - from : all);
    }
    if (at(pb, PB_VALUES)) {
        g_put_volume(at(pb, PB_VALUES), s->volume);
    }
    const uint32_t r = g_wave(0, e, pb);
    o2n_wr64(ev + EV_PLAYER, o2n_rd64(e + EV_PLAYER));
    return r;
}

static uint32_t wave(uint32_t what, uint8_t *ev, uint8_t *pb)
{
    if (what || !ev || !pb || !at(ev, EV_WAVE) || !__atomic_load_n(&g_groups, __ATOMIC_ACQUIRE)) {
        return g_wave(what, ev, pb);
    }
    g_lock();
    uint8_t *way[DEEP];
    const uint32_t n = way_of(pb, way);
    uint8_t *const top = way[n - 1u];
    bool quiet = begun(top);
    uint32_t no = NO_SOUND;
    if (!quiet) {
        O2nSoundGroup *g = NULL;
        no = of_battle(at(top, PB_SHEET), g_name_of(top), &g);
        if (no == NO_SOUND && (g = asked(way, n)) != NULL) {
            no = pick(g);
        }
        if (no != NO_SOUND) {
            heard(g, g_sheet_of(top), g_name_of(top), no);
            begin(top);
            count(0, 1);
            quiet = g_sound[no].how != O2N_SND_FILE;
        }
    } else {
        count(1, 1);
    }
    uint32_t r;
    if (quiet) {
        if (at(ev, EV_VALUES)) {
            g_put(at(ev, EV_VALUES), V_VOLUME, 0); /* 0.0f */
        }
        r = g_wave(what, ev, pb);
    } else {
        r = no == NO_SOUND ? g_wave(what, ev, pb) : instead(ev, pb, no);
    }
    g_unlock();
    return r;
}

/* The engine is told here whom to call for a wave, and keeps the first it was told. */
static int32_t cue_play(void **what)
{
    if (what[0] != (void *)(uintptr_t)wave) {
        g_wave = (uint32_t(*)(uint32_t, uint8_t *, uint8_t *))(uintptr_t)what[0];
        what[0] = (void *)(uintptr_t)wave;
    }
    return g_cue_play(what);
}

static int32_t wave_id(uint8_t *player, void *awb, uint32_t no)
{
    if (awb != (const void *)&k_in_cue && awb != (const void *)&k_alone) {
        return g_wave_id(player, awb, no);
    }
    if (no >= g_sounds) {
        return -1;
    }
    if (awb == (const void *)&k_alone) { /* no cue sheet gives it a volume */
        const uint8_t *const pb = at(player, 0x48);
        const uint8_t *const all = *g_all;
        if (pb >= all && pb < all + (uint64_t)*g_all_n * PB_SIZE && at(pb, PB_VALUES)) {
            g_put_volume(at(pb, PB_VALUES), g_sound[no].volume);
        }
    }
    return g_put_file(player, NULL, g_sound[no].path);
}

/* --- cues the game does not have ------------------------------------------ */

/* The game asks the sheet what cue a song's number is, and plays it by the name it is told. Where there is no such number but a mod has brought one it is as the sheet's others are, but for its number and its name. */
#define INFO_NAME 8u
static int32_t cue_info(const void *sheet, int32_t no, uint8_t *info)
{
    static char name[4][16];
    static uint32_t next;
    int32_t ok = g_cue_info(sheet, no, info);
    if (ok || !sheet || !info || no < 0 || !__atomic_load_n(&g_groups, __ATOMIC_ACQUIRE)) {
        return ok;
    }
    char song[16];
    const uint32_t at = song_name(song, no);
    const char *const s = g_sheet_name(sheet);
    const bool as_song = s && of_cue(sheet, s, -1, song);
    if (!s || (!as_song && !of_cue(sheet, s, no, NULL))) {
        return ok;
    }
    for (int32_t k = 0; k < 256 && !ok; k++) {
        ok = g_cue_info(sheet, k, info);
    }
    if (ok) {
        char *const n = name[next++ % 4u];
        const char *from = as_song ? song : song + at;
        uint32_t i = 0;
        for (; from[i] && i < 15u; i++) {
            n[i] = from[i];
        }
        n[i] = 0;
        o2n_wr32(info, (uint32_t)no);
        *(const char **)(void *)(info + INFO_NAME) = n;
    }
    return ok;
}

static void cue_name(uint8_t *player, void *sheet, const char *name)
{
    static uint8_t *with[16]; /* players that were given categories here */
    static uint32_t next;
    if (!player || !sheet || !name || !__atomic_load_n(&g_groups, __ATOMIC_ACQUIRE)) {
        g_cue_name(player, sheet, name);
        return;
    }
    g_lock();
    for (uint32_t i = 0; i < 16u; i++) {
        if (with[i] == player) {
            with[i] = NULL;
            g_no_category(player);
        }
    }
    O2nSoundGroup *g = g_there(sheet, name) ? NULL : of_cue(sheet, g_sheet_name(sheet), -1, name);
    const uint32_t no = g ? pick(g) : NO_SOUND;
    if (g && g_sound[no].how != O2N_SND_FILE) {
        g = NULL; /* the engine does not find the cue, and nothing is heard */
    }
    if (g) {
        const O2nSound *const s = &g_sound[no];
        heard(g, g_sheet_name(sheet), name, no);
        count(2, 1);
        g_ask_wave(player, &k_alone, (int32_t)no);
        g_ask_format(player, s->adx ? PLAYER_ADX : PLAYER_HCA);
        g_ask_channels(player, s->channels);
        g_ask_rate(player, (int32_t)s->rate);
        for (uint32_t i = 0; i < s->ncats; i++) {
            g_ask_category(player, s->cats[i]);
        }
        if (s->ncats) {
            with[next] = player;
            next = (next + 1u) % 16u;
        }
    }
    g_unlock();
    if (!g) {
        g_cue_name(player, sheet, name);
    }
}

/* --- the files ------------------------------------------------------------ */

typedef struct {
    uint32_t used, no;
    int64_t got;
} Open;
static Open g_open[64];

static const O2nSound *by_path(const char *p)
{
    uint32_t v = 0;
    for (p += sizeof(O2N_SND_PATH) - 1u; *p >= '0' && *p <= '9' && v < O2N_SND_MOST; p++) {
        v = v * 10u + (uint32_t)(*p - '0');
    }
    return v < g_sounds ? &g_sound[v] : NULL;
}

static int32_t io_exists(const char *path, int32_t *yes)
{
    *yes = by_path(path) != NULL;
    return 0;
}

static int32_t io_open(const char *path, int32_t mode, int32_t access, void **h)
{
    (void)mode;
    const O2nSound *const s = by_path(path);
    *h = NULL;
    if (!s || access) { /* 0: to be read */
        return -1;
    }
    for (uint32_t i = 0; i < sizeof(g_open) / sizeof(g_open[0]); i++) {
        if (!__atomic_exchange_n(&g_open[i].used, 1u, __ATOMIC_ACQUIRE)) {
            g_open[i].no = (uint32_t)(s - g_sound);
            g_open[i].got = 0;
            count(3, 1);
            *h = &g_open[i];
            return 0;
        }
    }
    return -1;
}

static int32_t io_close(void *h)
{
    __atomic_store_n(&((Open *)h)->used, 0u, __ATOMIC_RELEASE);
    return 0;
}

static int32_t io_size(void *h, int64_t *n)
{
    *n = g_sound[((const Open *)h)->no].size;
    return 0;
}

static int32_t io_read(void *h, int64_t from, int64_t n, void *to, int64_t cap)
{
    Open *const o = h;
    const O2nSound *const s = &g_sound[o->no];
    n = n < cap ? n : cap;
    n = from < 0 || from >= s->size ? 0 : n < s->size - from ? n : s->size - from;
    int64_t done = 0;
    while (done < n) {
        uint64_t got = 0;
        const uint32_t rc = o2n_romfs_file_read(&g_file[s->file], s->at + (uint64_t)(from + done), (uint64_t)(uintptr_t)to + (uint64_t)done, (uint64_t)(n - done), &got);
        if (rc || !got) {
            static uint32_t told;
            if (__atomic_fetch_add(&told, 1u, __ATOMIC_RELAXED) < 4u) {
                O2N_ERR("sounds: file %u of the card, 0x%lx of sound %u: 0x%x", s->file, (unsigned long)(from + done), o->no, rc);
            }
            o->got = done;
            count(5, 1);
            return -1;
        }
        done += (int64_t)got;
    }
    o->got = done;
    count(4, (uint32_t)((done + 1023) >> 10));
    return 0;
}

static int32_t io_read_complete(void *h, int32_t *yes)
{
    (void)h;
    *yes = 1;
    return 0;
}

static int32_t io_read_size(void *h, int64_t *n)
{
    *n = ((const Open *)h)->got;
    return 0;
}

static const FileIo k_io = {
    .exists = io_exists, .open = io_open, .close = io_close, .size = io_size, .read = io_read, .read_complete = io_read_complete, .read_size = io_read_size,
};
static Select g_select;

static int32_t by_name(const char *path, int32_t *device, const FileIo **io)
{
    if (path && path[0] == 'o' && path[1] == '2' && path[2] == 'n' && path[3] == ':') {
        *device = 0;
        *io = &k_io;
        return 0;
    }
    return g_select(path, device, io);
}

static int32_t select_io(Select fn)
{
    if (!fn) {
        return g_select_io(fn);
    }
    g_select = fn;
    return g_select_io(by_name);
}

/* --- files without a lock ------------------------------------------------- */

/* The game's sounds are locked with its key, and with a key the engine unlocks everything, also what is not locked. A locked file has the top bit set in its first letters. */
static int32_t hca_head(void *hca, const uint8_t *a, uint64_t an, const uint8_t *b, uint64_t bn, uint64_t *used)
{
    const uint8_t *const p = a && an ? a : b && bn ? b : NULL;
    if (p && *p == 'H') {
        g_hca_key(hca, NULL, 0);
        count(6, 1);
    }
    return g_hca_head(hca, a, an, b, bn, used);
}
