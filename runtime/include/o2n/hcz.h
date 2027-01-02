#pragma once

/*
 * The game's sounds (CRI HCA 3.0: 1024 samples a frame, every frame of a wave the same number of bytes), smaller, and to the bit the same once they are unpacked.
 *
 * A frame holds a loudness for each of 128 bands and the quantized numbers of the spectrum, each written with a fixed short code. Here the same numbers go through a range coder (two interleaved rANS states) that knows how likely each of
 * them is beside what lies round it: the bands below it, the largest number the band has had so far. How likely was counted once over the sounds of the game (src/common/hcz_table.h). What is as likely as not (signs, lower bits) lies
 * plain beside it. Every piece (64 KiB of a file) stands for itself.
 *
 * One source for both sides: the builder packs (evoker: engine/src/sounds.rs), the runtime unpacks (src/runtime/soundpack.c). Whole numbers only, no heap, no library.
 */

#include <stdbool.h>
#include <stdint.h>

#define HCZ_MARK 0x5Bu
#define HCZ_PIECE 0x10000u   /* the longest piece */
#define HCZ_FRAME 0x800u     /* the longest frame it takes */
#define HCZ_LISTS 3840u      /* 15 ways a band is quantized, 16 of how loud it is round it, 16 of what the band has had so far */
#define HCZ_LOUD 96u         /* the same for the loudness */
#define HCZ_LOUDS 48u        /* so many answers there; the last one: none of these, six bits follow */
#define HCZ_TABLE (2u * (16u * HCZ_LISTS + HCZ_LOUDS * HCZ_LOUD + 8u + 4u)) /* bytes of the table: the upper ends of each answer's share, of 4096 */

/* What has to be known of a wave to read its frames. */
typedef struct {
    uint64_t key;    /* of the cipher, the archive's own half mixed in; 0: there is none */
    uint16_t frame;  /* bytes a frame */
    uint8_t channels, cipher;
} HczWave;

/* A stretch of a piece: whole frames of a wave one behind the other (wave >= 0), or bytes that stay as they are (-1). */
typedef struct {
    int32_t wave;
    uint32_t bytes;
} HczPart;

/* The head of a wave, n bytes of it: false where it is none this can take. key: the game's; sub: the archive's own half. *head: how long it is; *frames: how many follow. */
bool hcz_head(const uint8_t *b, uint32_t n, uint64_t key, uint16_t sub, HczWave *w, uint32_t *head, uint32_t *frames);

/* Before anything else, once, and before a second thread comes in. */
bool hcz_ready(void);
bool hcz_start(const uint16_t *table); /* with another table than hcz_table.h (HCZ_TABLE bytes). False: it is not one */

typedef struct HczRoom HczRoom; /* what one call needs */
uint32_t hcz_room(void);        /* its size, for unpacking */
uint32_t hcz_pack_room(void);   /* and for packing */

/* b, n: a piece; its parts in their order, all of them together n bytes; the waves they name. The bytes written, 0: it does not fit into room. What comes out has been unpacked again and compared. */
uint32_t hcz_pack(HczRoom *r, const uint8_t *b, uint32_t n, const HczPart *part, uint32_t parts, const HczWave *wave, uint32_t waves, uint8_t *out, uint32_t room);

/* And back: all n bytes, or false. Whatever lies there, nothing is read or written outside. */
bool hcz_unpack(HczRoom *r, uint8_t *out, uint32_t n, const uint8_t *in, uint32_t m);

/* For whoever makes the table: every answer given while packing is counted here; NULL: nobody counts. */
typedef struct {
    uint32_t lists[HCZ_LISTS][16], loud[HCZ_LOUD][HCZ_LOUDS], step[8], kind[4];
} HczCount;
extern HczCount *g_hcz_count;
