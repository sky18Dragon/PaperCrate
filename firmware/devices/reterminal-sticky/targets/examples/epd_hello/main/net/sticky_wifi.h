/*
 * PaperCrate Wi-Fi Manager & SoftAP Provisioning Portal ("PaperCrate-Setup").
 * Uses NVS namespace "papercrate" to persist 2.4 GHz Wi-Fi & Mac Bridge host/port.
 */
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
    char host[65];
    uint16_t port;
    bool valid;
} sticky_wifi_cfg_t;

esp_err_t sticky_wifi_init_nvs(void);
esp_err_t sticky_wifi_load_config(sticky_wifi_cfg_t *out);
esp_err_t sticky_wifi_save_config(const sticky_wifi_cfg_t *cfg);
esp_err_t sticky_wifi_clear_config(void);

/* Blocks up to 15 s for the first IP. Whatever it returns, the link is then kept alive in the
 * background with backoff until sticky_wifi_stop() or sticky_wifi_start_portal(). */
esp_err_t sticky_wifi_connect(const sticky_wifi_cfg_t *cfg, bool ext_power);
void sticky_wifi_set_power_save(bool ext_power);
void sticky_wifi_stop(void);
bool sticky_wifi_is_connected(void);
void sticky_wifi_get_ip(char *buf, size_t len);

/* Starts "PaperCrate-Setup" SoftAP (192.168.4.1) + HTTP portal and blocks until saved & rebooted.
 * With a valid `existing` config it also reboots after 5 min without a connected client. */
void sticky_wifi_start_portal(const sticky_wifi_cfg_t *existing);

#ifdef __cplusplus
}
#endif
