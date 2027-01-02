/* .7z files that lie in memory, read with Igor Pavlov's LZMA SDK (public domain): everything else in this folder is his, unchanged. */
#include <stdlib.h>
#include <string.h>

#include "7z.h"
#include "7zAlloc.h"
#include "7zCrc.h"
#include "Lzma2Dec.h"

/* hole: so many bytes of the file are not there, behind its first 32. */
typedef struct {
    ILookInStream vt;
    const Byte *d;
    size_t n, at, hole;
} Mem;

/* What there is from where it stands on. */
static const Byte *here(const Mem *p, size_t *left) {
    if (!p->hole || p->at >= 32 + p->hole) {
        *left = p->n - (p->at - p->hole);
        return p->d + (p->at - p->hole);
    }
    *left = p->at < 32 ? 32 - p->at : 0;
    return p->d + (p->at < 32 ? p->at : 0);
}

typedef struct {
    Mem m;
    CSzArEx db;
    UInt32 block;
    Byte *out;
    size_t room;
} Seven;

static const ISzAlloc kAlloc = {SzAlloc, SzFree};

static SRes look(ILookInStreamPtr pp, const void **b, size_t *n) {
    Z7_CONTAINER_FROM_VTBL_TO_DECL_VAR_pp_vt_p(Mem)
    size_t left;
    *b = here(p, &left);
    if (*n > left) *n = left;
    return SZ_OK;
}

static SRes skip(ILookInStreamPtr pp, size_t n) {
    Z7_CONTAINER_FROM_VTBL_TO_DECL_VAR_pp_vt_p(Mem)
    size_t left;
    here(p, &left);
    if (n > left) return SZ_ERROR_INPUT_EOF;
    p->at += n;
    return SZ_OK;
}

static SRes take(ILookInStreamPtr pp, void *b, size_t *n) {
    Z7_CONTAINER_FROM_VTBL_TO_DECL_VAR_pp_vt_p(Mem)
    size_t left;
    const Byte *d = here(p, &left);
    if (*n > left) *n = left;
    memcpy(b, d, *n);
    p->at += *n;
    return SZ_OK;
}

static SRes seek(ILookInStreamPtr pp, Int64 *pos, ESzSeek from) {
    Z7_CONTAINER_FROM_VTBL_TO_DECL_VAR_pp_vt_p(Mem)
    const Int64 at = *pos + (from == SZ_SEEK_SET ? 0 : (Int64)(from == SZ_SEEK_CUR ? p->at : p->n + p->hole));
    if (at < 0 || (UInt64)at > p->n + p->hole) return SZ_ERROR_INPUT_EOF;
    p->at = (size_t)at;
    *pos = at;
    return SZ_OK;
}

/* The table of its checksums: once, before anything else. */
void seven_ready(void) {
    CrcGenerateTable();
}

void seven_close(Seven *s) {
    SzArEx_Free(&s->db, &kAlloc);
    SzFree(NULL, s->out);
    free(s);
}

/* The bytes stay the caller's, and have to stay where they are. all: more than n if they are only the first 32 bytes and the last ones of a file so long, and then only its list can be asked for. */
Seven *seven_open(const Byte *d, size_t n, UInt64 all) {
    if (all < n || (all > n && n < 64)) return NULL;
    Seven *s = calloc(1, sizeof(*s));
    if (!s) return NULL;
    s->m.vt.Look = look;
    s->m.vt.Skip = skip;
    s->m.vt.Read = take;
    s->m.vt.Seek = seek;
    s->m.d = d;
    s->m.n = n;
    s->m.hole = (size_t)(all - n);
    s->block = 0xFFFFFFFF;
    SzArEx_Init(&s->db);
    if (SzArEx_Open(&s->db, &s->m.vt, &kAlloc, &kAlloc) != SZ_OK) {
        seven_close(s);
        return NULL;
    }
    return s;
}

UInt32 seven_count(const Seven *s) {
    return s->db.NumFiles;
}

/* The length of its path without the end mark; 0: a folder, or a path longer than the room. */
size_t seven_entry(const Seven *s, UInt32 i, UInt16 *path, size_t room, UInt64 *size) {
    const size_t n = SzArEx_GetFileNameUtf16(&s->db, i, NULL);
    if (SzArEx_IsDir(&s->db, i) || n < 2 || n > room) return 0;
    SzArEx_GetFileNameUtf16(&s->db, i, path);
    *size = SzArEx_GetFileSize(&s->db, i);
    return n - 1;
}

/* One file: where it lies until the next is asked for. Files that were packed together are unpacked together, once. */
const Byte *seven_file(Seven *s, UInt32 i, size_t *n) {
    size_t at = 0;
    *n = 0;
    s->m.at = 0;
    if (SzArEx_Extract(&s->db, &s->m.vt, i, &s->block, &s->out, &s->room, &at, n, &kAlloc, &kAlloc) != SZ_OK) return NULL;
    return s->out ? s->out + at : (const Byte *)"";
}

/* Files that were packed together, and how: 0x21 LZMA2, 0x30101 LZMA, 0 not at all; OTHER is what only seven_file undoes. */
#define OTHER 0xFFFFFFFFu
typedef struct {
    const Byte *d;
    UInt64 n, whole;
    UInt32 way, nprops;
    Byte props[8];
} Solid;

UInt32 seven_solids(const Seven *s) {
    return s->db.db.NumFolders;
}

int seven_solid(const Seven *s, UInt32 k, Solid *o) {
    const CSzAr *a = &s->db.db;
    const Byte *data = a->CodersData + a->FoCodersOffsets[k];
    CSzData sd;
    CSzFolder f;
    sd.Data = data;
    sd.Size = a->FoCodersOffsets[(size_t)k + 1] - a->FoCodersOffsets[k];
    memset(o, 0, sizeof(*o));
    o->way = OTHER;
    if (SzGetNextFolderItem(&f, &sd) != SZ_OK) return 0;
    const UInt32 first = a->FoStartPackStreamIndex[k];
    const UInt64 from = s->db.dataPos + a->PackPositions[first];
    o->n = a->PackPositions[(size_t)first + 1] - a->PackPositions[first];
    o->whole = SzAr_GetFolderUnpackSize(a, k);
    if (s->m.hole || from > s->m.n || o->n > s->m.n - from) return 0;
    o->d = s->m.d + from;
    const CSzCoderInfo *c = &f.Coders[0];
    if (f.NumCoders != 1 || f.NumPackStreams != 1 || c->PropsSize > sizeof(o->props)) return 1;
    if (c->MethodID != 0x21 && c->MethodID != 0x30101 && !(c->MethodID == 0 && o->n == o->whole)) return 1;
    o->way = c->MethodID;
    o->nprops = c->PropsSize;
    memcpy(o->props, data + c->PropsOffset, c->PropsSize);
    return 1;
}

/* Which of the blocks a file lies in, and where; its checksum, if it has one. 0: it is empty. */
int seven_where(const Seven *s, UInt32 i, UInt32 *solid, UInt64 *at, UInt32 *crc, int *has) {
    const UInt32 k = s->db.FileToFolder[i];
    *has = SzBitWithVals_Check(&s->db.CRCs, i) ? 1 : 0;
    *crc = *has ? s->db.CRCs.Vals[i] : 0;
    if (k == (UInt32)-1) return 0;
    *solid = k;
    *at = s->db.UnpackPositions[i] - s->db.UnpackPositions[s->db.FolderToFile[k]];
    return 1;
}

UInt32 seven_crc(const Byte *d, size_t n) {
    return CrcCalc(d, n);
}

/* How much of what came before it a block's unpacking wants to see again. */
UInt64 seven_room(const Solid *o) {
    if (o->way == 0x21) {
        const Byte p = o->props[0];
        return p >= 40 ? 0xFFFFFFFFu : (UInt64)(2 | (p & 1)) << (p / 2 + 11);
    }
    CLzmaProps p;
    return o->way == 0x30101 && LzmaProps_Decode(&p, o->props, o->nprops) == SZ_OK ? p.dicSize : 0;
}

/* Unpacks `whole` bytes from d on, which need nothing from before them, and hands them out piece by piece; `take` says 0 when it has all it wants. 1: all of it has come, or as much as was wanted. */
int seven_run(const Solid *o, const Byte *d, size_t n, UInt64 whole, int (*take)(void *, const Byte *, size_t), void *of) {
    const size_t STEP = (size_t)1 << 20;
    if (o->way == 0) {
        for (UInt64 at = 0; at < whole; at += STEP) {
            const size_t k = whole - at < STEP ? (size_t)(whole - at) : STEP;
            if (!take(of, d + at, k)) return 1;
        }
        return 1;
    }
    UInt64 room = seven_room(o);
    if (room < STEP) room = STEP;
    if (room > whole) room = whole ? whole : 1; /* nothing is ever asked for again that is farther back */
    CLzma2Dec p;
    memset(&p, 0, sizeof(p));
    LzmaDec_CONSTRUCT(&p.decoder)
    const int two = o->way == 0x21;
    if ((two ? Lzma2Dec_AllocateProbs(&p, o->props[0], &kAlloc) : LzmaDec_AllocateProbs(&p.decoder, o->props, o->nprops, &kAlloc)) != SZ_OK) return 0;
    p.decoder.dic = malloc((size_t)room);
    p.decoder.dicBufSize = (SizeT)room;
    int ok = 0;
    if (p.decoder.dic) {
        if (two) Lzma2Dec_Init(&p);
        else LzmaDec_Init(&p.decoder);
        size_t at = 0;
        UInt64 done = 0;
        for (;;) {
            if (done == whole) {
                ok = 1;
                break;
            }
            if (p.decoder.dicPos == p.decoder.dicBufSize) p.decoder.dicPos = 0;
            const SizeT from = p.decoder.dicPos;
            SizeT most = p.decoder.dicBufSize - from, in = n - at;
            if (most > STEP) most = STEP;
            if (most > whole - done) most = (SizeT)(whole - done);
            ELzmaStatus status;
            const SRes r = two ? Lzma2Dec_DecodeToDic(&p, from + most, d + at, &in, LZMA_FINISH_ANY, &status) : LzmaDec_DecodeToDic(&p.decoder, from + most, d + at, &in, LZMA_FINISH_ANY, &status);
            const SizeT got = p.decoder.dicPos - from;
            at += in;
            if (r != SZ_OK || (!got && !in)) break;
            done += got;
            if (got && !take(of, p.decoder.dic + from, got)) {
                ok = 1;
                break;
            }
        }
        free(p.decoder.dic);
    }
    LzmaDec_FreeProbs(&p.decoder, &kAlloc);
    return ok;
}

/* A file of a .zip that is packed with LZMA: two bytes of a version, two that say how long what follows is, five of settings, the stream. */
int seven_zipped(const Byte *d, size_t n, Byte *out, size_t whole) {
    if (n < 9 || d[2] != 5 || d[3] != 0) return 0;
    SizeT left = n - 9, got = whole;
    ELzmaStatus how;
    return LzmaDecode(out, &got, d + 9, &left, d + 4, 5, LZMA_FINISH_ANY, &how, &kAlloc) == SZ_OK && got == whole;
}

/* Where an LZMA2 stream starts anew, so that several hands can unpack it at once: the packed and the unpacked place of each start. How many there are; 0: the stream is broken. */
size_t seven_starts(const Solid *o, UInt64 *packed, UInt64 *unpacked, size_t room) {
    const Byte *d = o->d;
    UInt64 p = 0, u = 0;
    size_t n = 0;
    for (;;) {
        if (p >= o->n) return 0;
        const Byte c = d[p];
        if (c == 0) return u == o->whole ? n : 0;
        if (p + 6 > o->n) return 0;
        const int anew = c == 1 || c >= 0xE0;
        if (anew) {
            if (n < room) {
                packed[n] = p;
                unpacked[n] = u;
            }
            n++;
        } else if (!n) return 0;
        if (c & 0x80) {
            u += ((UInt32)(c & 0x1F) << 16 | (UInt32)d[p + 1] << 8 | d[p + 2]) + 1;
            p += (UInt64)5 + (c >= 0xC0) + (((UInt32)d[p + 3] << 8 | d[p + 4]) + 1);
        } else if (c < 3) {
            const UInt32 k = ((UInt32)d[p + 1] << 8 | d[p + 2]) + 1;
            u += k;
            p += (UInt64)3 + k;
        } else return 0;
    }
}
