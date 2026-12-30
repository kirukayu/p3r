/* P3R fork (sf581): saves from elsewhere, taken in by themselves.
 *
 * What lies in <game>/save-import on the card (the builder puts it there: Steam's saves, or a console's own) goes into free slots; and as long as the game
 * has no save at all, so do those of another port of it on this console. A slot that is taken is never written over. It is done when the game first opens
 * its account save: that call waits (o2n_saves_open, ipc.c) until the supervisor is through, for a save can be open in one place only, and the game has not
 * looked at it yet: so they are there at the very first start, too. */
#include "o2n/saves.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <switch.h>

#include "o2n/log.h"
#include "o2n/save_steam.h"

#define SLOTS 15u    /* 1 to 15, and 1001 to 1015 for the second story */
#define NAMES 40u

/* P3R under other ports' numbers (P4rfa1t's profile). */
static const uint64_t k_other[] = {0x0100523ace3ce000ull};

static char g_dir[128], g_root[192];
static bool g_on, g_account;
static uint64_t g_uid[2];
static uint32_t g_ask;                          /* 0 nothing yet, 1 the game waits, 2 done */
static uint64_t g_hash[2][SLOTS + 1];           /* what lies in the slots: 0 nothing, 1 something that could not be read */

/* "SaveData012", "SaveData1003.sav": the slot, 0 for any other name. */
static uint32_t slot_of(const char *s)
{
    uint32_t n = 0, k = 8;
    if (strncasecmp(s, "SaveData", 8) != 0) {
        return 0;
    }
    for (; s[k] >= '0' && s[k] <= '9' && k < 12; k++) {
        n = n * 10u + (uint32_t)(s[k] - '0');
    }
    if (k < 11 || (s[k] && strcasecmp(s + k, ".sav") != 0)) {
        return 0;
    }
    return (n >= 1 && n <= SLOTS) || (n > 1000 && n <= 1000 + SLOTS) ? n : 0;
}

static uint8_t *read_all(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    uint8_t *b = NULL;
    *n = 0;
    if (f && fseek(f, 0, SEEK_END) == 0) {
        const long size = ftell(f);
        if (size > 0 && size <= (long)O2N_SAVE_MAX && fseek(f, 0, SEEK_SET) == 0) {
            b = malloc((size_t)size);
            if (b && fread(b, 1, (size_t)size, f) != (size_t)size) {
                free(b);
                b = NULL;
            }
            *n = b ? (size_t)size : 0;
        }
    }
    if (f) {
        fclose(f);
    }
    return b;
}

static bool write_all(const char *path, const uint8_t *b, size_t n)
{
    FILE *f = fopen(path, "wb");
    if (!f) {
        return false;
    }
    const bool ok = fwrite(b, 1, n, f) == n;
    return fclose(f) == 0 && ok;
}

static uint64_t hash(const uint8_t *b, size_t n)
{
    uint64_t h = 0xcbf29ce484222325ull ^ n;
    for (; n >= 8; b += 8, n -= 8) {
        uint64_t v;
        memcpy(&v, b, 8);
        h = (h ^ v) * 0x100000001b3ull;
        h ^= h >> 29;
    }
    while (n--) {
        h = (h ^ *b++) * 0x100000001b3ull;
    }
    return h ? h : 1;
}

/* The saves of a folder by their slots: how many. */
static uint32_t list(const char *dir, char name[NAMES][32])
{
    char path[256];
    snprintf(path, sizeof(path), "%s%s", dir, dir[strlen(dir) - 1] == ':' ? "/" : ""); /* a save's root is "name:/" */
    DIR *d = opendir(path);
    struct dirent *e;
    uint32_t n = 0;
    while (d && n < NAMES && (e = readdir(d)) != NULL) {
        if (e->d_type != DT_DIR && slot_of(e->d_name)) {
            uint32_t k = n++;
            for (; k && slot_of(name[k - 1]) > slot_of(e->d_name); k--) {
                memcpy(name[k], name[k - 1], sizeof(name[0]));
            }
            snprintf(name[k], sizeof(name[0]), "%.31s", e->d_name);
        }
    }
    if (d) {
        closedir(d);
    }
    return n;
}

static void slot_path(char *out, size_t size, uint32_t slot)
{
    snprintf(out, size, "%s/SaveData%03u", g_root, slot);
}

static bool commit(void)
{
    const Result rc = g_account ? fsdevCommitDevice("o2nsave") : 0;
    if (R_FAILED(rc)) {
        O2N_ERR("saves: commit 0x%x", rc);
    }
    return R_SUCCEEDED(rc);
}

static bool put_slot(uint32_t slot, const uint8_t *b, size_t n)
{
    char path[256];
    slot_path(path, sizeof(path), slot);
    if (!write_all(path, b, n) || !commit()) { /* one after the other: the save's journal does not hold all of them at once */
        remove(path); /* the slot was free: half a file must not go in with the next commit */
        return false;
    }
    g_hash[slot > 1000][slot % 1000] = hash(b, n);
    return true;
}

/* What lies in the slots. */
static void slots(void)
{
    for (uint32_t k = 0; k < 2 * SLOTS; k++) {
        const uint32_t slot = k % SLOTS + 1u, far = k / SLOTS;
        char path[256];
        size_t n;
        slot_path(path, sizeof(path), slot + 1000u * far);
        uint8_t *b = read_all(path, &n);
        struct stat st;
        g_hash[far][slot] = b ? hash(b, n) : stat(path, &st) == 0 ? 1 : 0; /* there, but not to be read: taken all the same */
        free(b);
    }
}

/* One file into the slot of its own number, or, with any, into the first free one. True: it is in a slot now, or was before. */
static bool take_one(const char *path, uint32_t slot, bool any, uint32_t *in)
{
    const char *why = "not a save of the game";
    const uint32_t far = slot > 1000;
    size_t n;
    uint8_t *b = read_all(path, &n);
    const O2nSaveKind kind = b ? o2n_save_kind(b, n) : O2N_SAVE_NONE;
    if (kind == O2N_SAVE_STEAM) {
        uint8_t *c = o2n_save_from_steam(b, n, 0, &n, &why);
        free(b);
        b = c;
    }
    const uint64_t h = b && kind != O2N_SAVE_NONE ? hash(b, n) : 0;
    bool there = false;
    for (uint32_t s = 1; h && s <= SLOTS; s++) {
        there = there || g_hash[far][s] == h;
    }
    if (h && !there) {
        if (any) {
            char inside[16];
            uint32_t s = 1;
            while (s <= SLOTS && g_hash[far][s]) {
                s++;
            }
            slot = s <= SLOTS ? s + 1000u * far : 0;
            why = "no free slot: it stays where it is";
            snprintf(inside, sizeof(inside), "SaveData%03u", slot);
            if (slot && !o2n_save_rename(b, n, inside)) {
                slot = 0;
                why = "its own name was not found in it";
            }
        }
        there = slot && put_slot(slot, b, n);
        *in += there ? 1u : 0u;
        why = slot ? "it could not be written" : why;
    }
    free(b);
    if (there) {
        O2N_INFO("saves: %s: slot %u%s", path, slot, kind == O2N_SAVE_STEAM ? ", from Steam" : "");
    } else {
        O2N_ERR("saves: %s was not taken: %s", path, why);
    }
    return there;
}

/* The saves of a folder into free slots: how many. clear: whatever is in a slot is taken out of the folder. */
static uint32_t take(const char *from, bool clear)
{
    char name[NAMES][32], path[256];
    const uint32_t n = list(from, name);
    bool done[NAMES] = {false};
    uint32_t in = 0;
    slots();
    for (uint32_t pass = 0; pass < 2; pass++) { /* first whoever finds their own number free */
        for (uint32_t k = 0; k < n; k++) {
            const uint32_t slot = slot_of(name[k]);
            if (done[k] || (!pass && g_hash[slot > 1000][slot % 1000])) {
                continue;
            }
            snprintf(path, sizeof(path), "%s/%s", from, name[k]);
            done[k] = take_one(path, slot, pass != 0, &in);
            if (done[k] && clear) {
                remove(path);
            }
        }
    }
    return in;
}

/* Another port's saves, opened to read only: how many came in. */
static uint32_t other(void)
{
    uint32_t in = 0;
    for (uint32_t k = 0; k < sizeof(k_other) / sizeof(k_other[0]); k++) {
        FsSaveDataAttribute at = {.application_id = k_other[k], .save_data_type = FsSaveDataType_Account};
        at.uid.uid[0] = g_uid[0];
        at.uid.uid[1] = g_uid[1];
        FsFileSystem fs;
        if (R_FAILED(fsOpenReadOnlySaveDataFileSystem(&fs, FsSaveDataSpaceId_User, &at))) {
            continue; /* it is not on this console, or this player has none in it */
        }
        if (fsdevMountDevice("o2nold", fs) < 0) {
            fsFsClose(&fs);
            continue;
        }
        in += take("o2nold:", false);
        fsdevUnmountDevice("o2nold");
    }
    return in;
}

/* False: the game has no save data yet (its very first start): it makes them and opens them again. */
static bool work(void)
{
    AccountUid uid = {{g_uid[0], g_uid[1]}};
    const uint64_t t = armGetSystemTick();
    if (g_account && R_FAILED(fsdevMountSaveData("o2nsave", 0, uid))) {
        return false;
    }
    char dir[160], name[NAMES][32];
    snprintf(dir, sizeof(dir), "%s/save-import", g_dir);
    const uint32_t had = list(g_root, name), lie = list(dir, name), card = lie ? take(dir, true) : 0;
    const uint32_t port = !had && !card ? other() : 0;
    if (lie) {
        rmdir(dir); /* it stays as long as something is in it */
    }
    if (g_account) {
        fsdevUnmountDevice("o2nsave");
    }
    O2N_INFO("saves: %u ms; %u were there, the card gave %u of %u, another port %u", (unsigned)(armTicksToNs(armGetSystemTick() - t) / 1000000u), had, card, lie, port);
    return true;
}

void o2n_saves_setup(const char *dir, const char *test)
{
    snprintf(g_dir, sizeof(g_dir), "%s", dir);
    g_account = !test;
    if (test) {
        snprintf(g_root, sizeof(g_root), "%s/%s", dir, test);
    } else {
        snprintf(g_root, sizeof(g_root), "o2nsave:");
    }
    g_on = true;
}

void o2n_saves_tick(void)
{
    if (__atomic_load_n(&g_ask, __ATOMIC_ACQUIRE) == 1u) {
        __atomic_store_n(&g_ask, work() ? 2u : 0u, __ATOMIC_RELEASE);
    }
}

void o2n_saves_open(uint64_t uid0, uint64_t uid1)
{
    if (!g_on || __atomic_load_n(&g_ask, __ATOMIC_ACQUIRE) != 0u) {
        return;
    }
    g_uid[0] = uid0;
    g_uid[1] = uid1;
    __atomic_store_n(&g_ask, 1u, __ATOMIC_RELEASE);
    while (__atomic_load_n(&g_ask, __ATOMIC_ACQUIRE) == 1u) {
        svcSleepThread(2000000);
    }
}
