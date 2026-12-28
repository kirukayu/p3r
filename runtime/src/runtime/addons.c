/* P3R fork (sf355, sf364): the game's add-on contents (o2n/addons.h). All but o2n_addons_set runs on game threads (GAME_THREAD_OBJS: no SIMD, no newlib). */
#include "o2n/addons.h"

#include "o2n/ipc.h"
#include "o2n/romfs.h"
#include "o2n/util.h"

#define RC_NOT_FOUND O2N_FS_RC(1002) /* what MountAddOnContent says for a content that is not there */

static struct {
    int32_t no;
    O2nRomfsImage img;
} g_a[O2N_ADDONS_MOST];
static uint32_t g_n;

bool o2n_addons_set(const O2nAddon *list, uint32_t n, char *err, size_t errsz)
{
    g_n = 0;
    for (uint32_t i = 0; i < n && i < O2N_ADDONS_MOST; i++) {
        const O2nRomfsEntry e = {.path = list[i].name};
        err[0] = 0;
        if (o2n_romfs_build(&e, 1, &g_a[i].img, err, errsz) != 0) {
            while (i--) {
                o2n_romfs_free(&g_a[i].img);
            }
            return false;
        }
        g_a[i].no = list[i].no;
    }
    g_n = n < O2N_ADDONS_MOST ? n : O2N_ADDONS_MOST;
    return true;
}

/* nn::aoc::CountAddOnContent() */
int o2n_addons_count(void)
{
    return (int)g_n;
}

/* nn::aoc::ListAddOnContent(int *out, int offset, int count): how many it has written. */
int o2n_addons_list(int32_t *out, int offset, int count)
{
    int k = 0;
    for (int64_t i = offset < 0 ? 0 : offset; out && i < (int64_t)g_n && k < count; i++) {
        out[k++] = g_a[i].no;
    }
    return k;
}

/* nn::aoc::PrepareAddOnContent(int index): a result. */
uint32_t o2n_addons_prepare(int index)
{
    return index > 0 && o2n_addons_of(O2N_ADDONS_BASE + (uint32_t)index) >= 0 ? 0u : RC_NOT_FOUND;
}

/* nn::aoc::GetAddOnContentBaseId() */
uint64_t o2n_addons_base(void)
{
    return O2N_ADDONS_BASE;
}

/* nn::aoc::NotifyMountAddOnContent(nn::ncm::DataId), NotifyUnmountAddOnContent: the system need not know. */
uint32_t o2n_addons_notify(uint64_t data_id)
{
    (void)data_id;
    return 0;
}

int o2n_addons_of(uint64_t data_id)
{
    for (uint32_t i = 0; i < g_n; i++) {
        if (data_id == O2N_ADDONS_BASE + (uint32_t)g_a[i].no) {
            return (int)i;
        }
    }
    return -1;
}

uint64_t o2n_addons_size(uint32_t k)
{
    return k < g_n ? g_a[k].img.size : 0;
}

uint32_t o2n_addons_read(uint32_t k, uint64_t off, uint64_t addr, uint64_t size)
{
    while (size) {
        O2nRomfsSpan s;
        if (k >= g_n || !o2n_romfs_span(&g_a[k].img, off, size, &s) || !s.len || s.kind == O2N_ROMFS_SPAN_FILE) { /* (its one file is empty) */
            return O2N_FS_RC_OUT_OF_RANGE;
        }
        if (s.kind == O2N_ROMFS_SPAN_MEM) {
            o2n_memcpy((void *)(uintptr_t)addr, s.mem, s.len);
        } else {
            o2n_memset((void *)(uintptr_t)addr, 0, s.len);
        }
        off += s.len;
        addr += s.len;
        size -= s.len;
    }
    return 0;
}
