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

static inline uint8_t swap_nibbles(uint8_t b)
{
    return (uint8_t)(((b & 0x0FU) << 4) | ((b >> 4) & 0x0FU));
}

static inline uint8_t reverse_bits8(uint8_t b)
{
    b = (uint8_t)(((b & 0xF0U) >> 4) | ((b & 0x0FU) << 4));
    b = (uint8_t)(((b & 0xCCU) >> 2) | ((b & 0x33U) << 2));
    b = (uint8_t)(((b & 0xAAU) >> 1) | ((b & 0x55U) << 1));
    return b;
}

void pico_gray16_rotate_180(uint8_t *buf, size_t len)
{
    if (!buf || len == 0) return;
    size_t i = 0;
    size_t j = len - 1U;
    while (i < j) {
        uint8_t a = swap_nibbles(buf[i]);
        uint8_t b = swap_nibbles(buf[j]);
        buf[i] = b;
        buf[j] = a;
        i++;
        j--;
    }
    if (i == j) {
        buf[i] = swap_nibbles(buf[i]);
    }
}

void pico_mono_rotate_180(uint8_t *buf, size_t len)
{
    if (!buf || len == 0) return;
    size_t i = 0;
    size_t j = len - 1U;
    while (i < j) {
        uint8_t a = reverse_bits8(buf[i]);
        uint8_t b = reverse_bits8(buf[j]);
        buf[i] = b;
        buf[j] = a;
        i++;
        j--;
    }
    if (i == j) {
        buf[i] = reverse_bits8(buf[i]);
    }
}

uint8_t pico_gray8_to_gray4(uint8_t gray8)
{
    unsigned q = ((unsigned)gray8 * 15U + 127U) / 255U;
    if (q == 1U && gray8 <= 13U) {
        q = 0U;
    }
    return (uint8_t)q;
}
