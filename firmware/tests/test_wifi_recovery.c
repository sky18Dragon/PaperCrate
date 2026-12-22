#include <stdio.h>

#include "wifi_recovery.h"

#define CHECK(cond) do { if (!(cond)) { printf("FAIL line %d: %s\n", __LINE__, #cond); return 1; } } while (0)

int main(void)
{
    static const uint32_t expected[] = {1000, 2000, 4000, 8000, 16000, 32000, 60000, 60000};
    for (uint32_t i = 0; i < sizeof(expected) / sizeof(expected[0]); i++) {
        CHECK(wifi_reconnect_delay_ms(i) == expected[i]);
    }
    CHECK(wifi_reconnect_delay_ms(UINT32_MAX) == WIFI_RECONNECT_MAX_MS);

    CHECK(!wifi_portal_should_retry(true, WIFI_PORTAL_IDLE_MS - 1U));
    CHECK(wifi_portal_should_retry(true, WIFI_PORTAL_IDLE_MS));
    CHECK(!wifi_portal_should_retry(false, UINT32_MAX));

    printf("PASS: test_wifi_recovery\n");
    return 0;
}
