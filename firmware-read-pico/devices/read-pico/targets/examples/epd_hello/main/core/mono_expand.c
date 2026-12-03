#include "mono_expand.h"

static const uint8_t k_pair_to_4bpp[4] = {
    0x00, /* 00: even=black(0), odd=black(0) */
    0xF0, /* 01: even=black(0), odd=white(F) */
    0x0F, /* 10: even=white(F), odd=black(0) */
    0xFF, /* 11: even=white(F), odd=white(F) */
};

void pico_mono_to_gray16(const uint8_t *mono_src, uint8_t *gray16_dst, size_t mono_bytes)
{
    if (!mono_src || !gray16_dst || mono_bytes == 0) return;
    for (size_t i = 0; i < mono_bytes; i++) {
        uint8_t b = mono_src[i];
        gray16_dst[i * 4U + 0U] = k_pair_to_4bpp[(b >> 6) & 0x03U];
        gray16_dst[i * 4U + 1U] = k_pair_to_4bpp[(b >> 4) & 0x03U];
        gray16_dst[i * 4U + 2U] = k_pair_to_4bpp[(b >> 2) & 0x03U];
        gray16_dst[i * 4U + 3U] = k_pair_to_4bpp[b & 0x03U];
    }
}
