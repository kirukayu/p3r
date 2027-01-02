/* A row of blocks at a time with Rich Geldreich's bc7enc (bc7enc.cpp, unchanged). */
#include "bc7enc.h"

/* Once, before anything else. */
extern "C" void bc7_ready(void) {
    bc7enc_compress_block_init();
}

/* So many blocks of 4 x 4 points, each 64 bytes of red, green, blue and alpha, into 16 bytes each. */
extern "C" void bc7_blocks(const uint8_t *from, uint8_t *to, size_t n) {
    bc7enc_compress_block_params p;
    bc7enc_compress_block_params_init(&p);
    bc7enc_compress_block_params_init_linear_weights(&p);
    p.m_uber_level = 1;
    for (size_t i = 0; i < n; i++) bc7enc_compress_block(to + 16 * i, from + 64 * i, &p);
}
