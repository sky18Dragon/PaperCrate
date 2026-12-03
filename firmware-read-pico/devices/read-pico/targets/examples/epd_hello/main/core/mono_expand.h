#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Expand 1bpp MSB-first monochrome buffer (1=white, 0=black) into Read Pico
 * 4bpp packed nibbles (even x in low nibble [3:0], odd x in high nibble [7:4],
 * 0=black..15=white). `gray16_dst` must have capacity `mono_bytes * 4`.
 */
void pico_mono_to_gray16(const uint8_t *mono_src, uint8_t *gray16_dst, size_t mono_bytes);

#ifdef __cplusplus
}
#endif
