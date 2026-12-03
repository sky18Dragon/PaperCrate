#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "mono_expand.h"

static void test_all_four_bit_pairs(void)
{
    /* Byte bits MSB->LSB:
     * 0b00 01 10 11 = 0x1B
     * pair 0 (00) -> 0x00 (even=0, odd=0)
     * pair 1 (01) -> 0xF0 (even=0, odd=F)
     * pair 2 (10) -> 0x0F (even=F, odd=0)
     * pair 3 (11) -> 0xFF (even=F, odd=F)
     */
    const uint8_t mono[1] = {0x1BU};
    uint8_t out[4] = {0};
    pico_mono_to_gray16(mono, out, sizeof(mono));
    assert(out[0] == 0x00U);
    assert(out[1] == 0xF0U);
    assert(out[2] == 0x0FU);
    assert(out[3] == 0xFFU);
}

static void test_full_pico_frame_length(void)
{
    static uint8_t mono[103968];
    static uint8_t gray16[415872];
    memset(mono, 0xAAU, sizeof(mono)); /* 10101010 -> alternating white(even), black(odd) -> 0x0F */
    pico_mono_to_gray16(mono, gray16, sizeof(mono));
    assert(gray16[0] == 0x0FU);
    assert(gray16[sizeof(gray16) - 1U] == 0x0FU);
}

int main(void)
{
    test_all_four_bit_pairs();
    test_full_pico_frame_length();
    printf("PASS: test_mono_expand (2 suites)\n");
    return 0;
}
