#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char ssid[33];
    char pass[65];
    char host[64];
    uint16_t port;
    bool valid;
} pico_wifi_cfg_t;

esp_err_t pico_wifi_init_nvs(void);
esp_err_t pico_wifi_load_config(pico_wifi_cfg_t *out);
esp_err_t pico_wifi_save_config(const pico_wifi_cfg_t *cfg);
esp_err_t pico_wifi_clear_config(void);

/* Blocks up to 15 s for the first IP. Whatever it returns, the link is then kept alive in the
 * background with backoff until pico_wifi_stop() or pico_wifi_start_portal(). Starts in low-latency mode. */
esp_err_t pico_wifi_connect(const pico_wifi_cfg_t *cfg);
void pico_wifi_stop(void);
/* true: radio always on (fast round trips); false: WIFI_PS_MAX_MODEM. No-op when unchanged. */
void pico_wifi_set_low_latency(bool enable);
bool pico_wifi_is_connected(void);
void pico_wifi_get_ip(char *buf, size_t len);

/* Blocking SoftAP captive provisioning portal ("PaperCrate-Setup", http://192.168.4.1).
 * Saves to NVS and restarts the MCU on POST /save. With a valid `existing` config it also
 * restarts after 5 min without a connected client. */
void pico_wifi_start_portal(const pico_wifi_cfg_t *existing);

#ifdef __cplusplus
}
#endif
