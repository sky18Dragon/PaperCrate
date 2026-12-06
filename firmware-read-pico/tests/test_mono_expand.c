#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "mono_expand.h"

static void test_all_four_bit_pairs(void)
{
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
    memset(mono, 0xAAU, sizeof(mono));
    pico_mono_to_gray16(mono, gray16, sizeof(mono));
    assert(gray16[0] == 0x0FU);
    assert(gray16[sizeof(gray16) - 1U] == 0x0FU);
}

static void test_rotate_180_gray16(void)
{
    uint8_t buf[4] = {0x10U, 0x32U, 0x54U, 0x76U};
    uint8_t orig[4];
    memcpy(orig, buf, sizeof(orig));

    pico_gray16_rotate_180(buf, sizeof(buf));
    /* Reverse bytes and swap nibbles */
    assert(buf[0] == 0x67U);
    assert(buf[1] == 0x45U);
    assert(buf[2] == 0x23U);
    assert(buf[3] == 0x01U);

    /* Rotating twice restores original */
    pico_gray16_rotate_180(buf, sizeof(buf));
    assert(memcmp(buf, orig, sizeof(orig)) == 0);
}

static void test_rotate_180_mono(void)
{
    /* [0]=0b10000000 (first px white), [1]=0b00000010 (second-to-last px white) */
    uint8_t buf[2] = {0x80U, 0x02U};
    uint8_t orig[2];
    memcpy(orig, buf, sizeof(orig));

    pico_mono_rotate_180(buf, sizeof(buf));
    /* [0] becomes rev(0x02)=0x40, [1] becomes rev(0x80)=0x01 */
    assert(buf[0] == 0x40U);
    assert(buf[1] == 0x01U);

    pico_mono_rotate_180(buf, sizeof(buf));
    assert(memcmp(buf, orig, sizeof(orig)) == 0);
}

int main(void)
{
    test_all_four_bit_pairs();
    test_full_pico_frame_length();
    test_rotate_180_gray16();
    test_rotate_180_mono();
    printf("PASS: test_mono_expand (4 suites)\n");
    return 0;
}
