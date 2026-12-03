#include "bridge_client.h"

#include <stdio.h>
#include <string.h>

#include "bsp_epd.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "mini_json.h"

static const char *TAG = "bridge_client";

#define MONO_CACHE_SLOTS 16

typedef struct {
    bool valid;
    char shelf[16];
    int album_index;
    bool landscape;
    uint32_t seq;
    uint8_t *buf;
} mono_cache_slot_t;

static mono_cache_slot_t s_cache[MONO_CACHE_SLOTS];
static uint32_t s_lru_seq;

esp_err_t bridge_cache_init(void)
{
    for (int i = 0; i < MONO_CACHE_SLOTS; i++) {
        if (!s_cache[i].buf) {
            s_cache[i].buf = heap_caps_malloc(BSP_EPD_FRAME_BYTES, MALLOC_CAP_SPIRAM);
            if (!s_cache[i].buf) return ESP_ERR_NO_MEM;
        }
        s_cache[i].valid = false;
    }
    return ESP_OK;
}

void bridge_cache_clear(void)
{
    for (int i = 0; i < MONO_CACHE_SLOTS; i++) {
        s_cache[i].valid = false;
    }
}

static void parse_state_json(const char *json, bridge_state_t *out)
{
    memset(out, 0, sizeof(*out));
    out->online = true;
    snprintf(out->mode, sizeof(out->mode), "idle");
    snprintf(out->shelf, sizeof(out->shelf), "crate");

    mini_json_get_string(json, "mode", out->mode, sizeof(out->mode));
    mini_json_get_bool(json, "playing", &out->playing);
    mini_json_get_string(json, "shelf", out->shelf, sizeof(out->shelf));
    mini_json_get_int(json, "album_index", &out->album_index);
    mini_json_get_int(json, "album_count", &out->album_count);
    mini_json_get_int(json, "frame_ver", &out->frame_ver);
}

static esp_err_t http_request_json(const sticky_wifi_cfg_t *cfg, const char *path,
                                     const char *post_body, char *resp_buf, size_t resp_cap)
{
    char url[192];
    snprintf(url, sizeof(url), "http://%s:%u%s", cfg->host, cfg->port, path);

    esp_http_client_config_t hcfg = {
        .url = url,
        .timeout_ms = 2500,
        .method = post_body ? HTTP_METHOD_POST : HTTP_METHOD_GET,
    };
    esp_http_client_handle_t client = esp_http_client_init(&hcfg);
    if (!client) return ESP_ERR_NO_MEM;

    if (post_body) {
        esp_http_client_set_header(client, "Content-Type", "application/json");
    }

    int write_len = post_body ? (int)strlen(post_body) : 0;
    esp_err_t err = esp_http_client_open(client, write_len);
    if (err == ESP_OK && write_len > 0) {
        int w = esp_http_client_write(client, post_body, write_len);
        if (w < 0) err = ESP_FAIL;
    }
    if (err == ESP_OK) {
        int clen = esp_http_client_fetch_headers(client);
        (void)clen;
        int status = esp_http_client_get_status_code(client);
        if (status != 200) {
            err = ESP_ERR_HTTP_INVALID_TRANSPORT;
        } else {
            size_t total = 0;
            while (total + 1 < resp_cap) {
                int r = esp_http_client_read(client, resp_buf + total, (int)(resp_cap - 1 - total));
                if (r <= 0) break;
                total += (size_t)r;
            }
            resp_buf[total] = '\0';
        }
    }

    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    return err;
}

static esp_err_t http_fetch_binary(const sticky_wifi_cfg_t *cfg, const char *path,
                                     uint8_t *dst_buf, size_t expected_bytes)
{
    char url[224];
    snprintf(url, sizeof(url), "http://%s:%u%s", cfg->host, cfg->port, path);

    esp_http_client_config_t hcfg = {
        .url = url,
        .timeout_ms = 5000,
        .method = HTTP_METHOD_GET,
    };
    esp_http_client_handle_t client = esp_http_client_init(&hcfg);
    if (!client) return ESP_ERR_NO_MEM;

    esp_err_t err = esp_http_client_open(client, 0);
    if (err == ESP_OK) {
        esp_http_client_fetch_headers(client);
        int status = esp_http_client_get_status_code(client);
        if (status != 200) {
            err = ESP_ERR_HTTP_INVALID_TRANSPORT;
        } else {
            size_t total = 0;
            while (total < expected_bytes) {
                int r = esp_http_client_read(client, (char *)(dst_buf + total), (int)(expected_bytes - total));
                if (r <= 0) break;
                total += (size_t)r;
            }
            if (total != expected_bytes) {
                ESP_LOGW(TAG, "Short binary read %u/%u from %s",
                         (unsigned)total, (unsigned)expected_bytes, path);
                err = ESP_ERR_INVALID_SIZE;
            }
        }
    }

    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    return err;
}

esp_err_t bridge_client_poll_health(const sticky_wifi_cfg_t *cfg, bridge_state_t *out)
{
    char resp[1024] = {0};
    esp_err_t err = http_request_json(cfg, "/api/health", NULL, resp, sizeof(resp));
    if (err != ESP_OK) {
        if (out) out->online = false;
        return err;
    }
    if (out) parse_state_json(resp, out);
    return ESP_OK;
}

esp_err_t bridge_client_send_cmd(const sticky_wifi_cfg_t *cfg,
                                 const char *action,
                                 const char *shelf,
                                 int album_index,
                                 const char *posture,
                                 uint8_t battery_pct,
                                 bool ext_pwr,
                                 bridge_state_t *out)
{
    char body[256];
    snprintf(body, sizeof(body),
             "{\"action\":\"%s\",\"shelf\":\"%s\",\"album_index\":%d,"
             "\"posture\":\"%s\",\"battery_pct\":%u,\"ext_pwr\":%s}",
             action ? action : "heartbeat",
             shelf ? shelf : "crate",
             album_index,
             posture ? posture : "unknown",
             battery_pct,
             ext_pwr ? "true" : "false");

    char resp[1024] = {0};
    esp_err_t err = http_request_json(cfg, "/api/cmd", body, resp, sizeof(resp));
    if (err != ESP_OK) {
        if (out) out->online = false;
        return err;
    }
    if (out) parse_state_json(resp, out);
    return ESP_OK;
}

esp_err_t bridge_client_fetch_current_gray4(const sticky_wifi_cfg_t *cfg,
                                            bool landscape,
                                            uint8_t *dst_96k)
{
    char path[96];
    snprintf(path, sizeof(path), "/api/frame/current?fmt=gray4&orient=%s",
             landscape ? "landscape" : "portrait");
    return http_fetch_binary(cfg, path, dst_96k, BSP_EPD_GRAY4_FRAME_BYTES);
}

esp_err_t bridge_client_fetch_shelf_mono(const sticky_wifi_cfg_t *cfg,
                                         const char *shelf,
                                         int album_index,
                                         bool landscape,
                                         uint8_t *dst_48k)
{
    const char *sh = shelf ? shelf : "crate";
    for (int i = 0; i < MONO_CACHE_SLOTS; i++) {
        if (s_cache[i].valid &&
            s_cache[i].album_index == album_index &&
            s_cache[i].landscape == landscape &&
            strcmp(s_cache[i].shelf, sh) == 0) {
            s_cache[i].seq = ++s_lru_seq;
            memcpy(dst_48k, s_cache[i].buf, BSP_EPD_FRAME_BYTES);
            return ESP_OK;
        }
    }

    char path[128];
    snprintf(path, sizeof(path), "/api/shelf/%s/%d/frame?fmt=mono&orient=%s",
             sh, album_index, landscape ? "landscape" : "portrait");
    esp_err_t err = http_fetch_binary(cfg, path, dst_48k, BSP_EPD_FRAME_BYTES);
    if (err != ESP_OK) return err;

    /* Store into LRU cache slot */
    int victim = 0;
    uint32_t oldest = UINT32_MAX;
    for (int i = 0; i < MONO_CACHE_SLOTS; i++) {
        if (!s_cache[i].valid) {
            victim = i;
            break;
        }
        if (s_cache[i].seq < oldest) {
            oldest = s_cache[i].seq;
            victim = i;
        }
    }
    if (s_cache[victim].buf) {
        s_cache[victim].valid = true;
        snprintf(s_cache[victim].shelf, sizeof(s_cache[victim].shelf), "%s", sh);
        s_cache[victim].album_index = album_index;
        s_cache[victim].landscape = landscape;
        s_cache[victim].seq = ++s_lru_seq;
        memcpy(s_cache[victim].buf, dst_48k, BSP_EPD_FRAME_BYTES);
    }
    return ESP_OK;
}
