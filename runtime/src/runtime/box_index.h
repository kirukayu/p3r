/* The boxes' index list, 16 bit, for BOXCULL_INSTS boxes (55296 bytes): corner k of a box lies at (k & 1, k & 2, k & 4), box n's corners are the numbers 8 n + k. */
#pragma once
#include <stdint.h>
static inline void box_index_fill(uint16_t *to, uint32_t boxes)
{
    static const uint8_t k_corner[36] = {0, 2, 1, 1, 2, 3, 4, 5, 6, 5, 7, 6, 0, 1, 4, 1, 5, 4, 2, 6, 3, 3, 6, 7, 0, 4, 2, 2, 4, 6, 1, 3, 5, 3, 7, 5};
    for (uint32_t n = 0; n < boxes; n++) {
        for (uint32_t i = 0; i < 36u; i++) {
            to[36u * n + i] = (uint16_t)(8u * n + k_corner[i]);
        }
    }
}
