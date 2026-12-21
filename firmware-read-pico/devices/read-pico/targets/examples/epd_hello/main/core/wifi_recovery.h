/*
 * Wi-Fi recovery timing: runtime STA reconnect backoff and setup-portal idle timeout.
 * Hardware-independent so it can be tested on the host.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define WIFI_RECONNECT_MIN_MS    1000U
#define WIFI_RECONNECT_MAX_MS    60000U
#define WIFI_PORTAL_IDLE_MS      300000U

/* Delay before reconnect attempt N (0-based): 1 s doubling up to 60 s. */
static inline uint32_t wifi_reconnect_delay_ms(uint32_t attempt)
{
    if (attempt >= 6U) return WIFI_RECONNECT_MAX_MS;
    return WIFI_RECONNECT_MIN_MS << attempt;
}

/* Leave the portal only when saved credentials exist and nobody has used it for a while. */
static inline bool wifi_portal_should_retry(bool has_config, uint32_t idle_ms)
{
    return has_config && idle_ms >= WIFI_PORTAL_IDLE_MS;
}
