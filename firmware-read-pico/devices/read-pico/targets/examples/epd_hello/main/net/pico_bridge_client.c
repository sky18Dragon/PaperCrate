#include "pico_bridge_client.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "bsp_epd.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "mini_json.h"

static const char *TAG = "pico_bridge";

/* 4 x 103,968 B = 415,872 B (~406 KB) PSRAM budget for mono browse previews */
#define PICO_MONO_CACHE_SLOTS 4

typedef struct {
    bool valid;
    char shelf[16];
    int album_index;
    bool landscape;
    uint32_t seq;
    uint8_t *buf;
} pico_mono_cache_slot_t;

typedef struct {
    bool saw_profile_hdr;
    bool profile_match;
} frame_hdr_check_t;

static pico_mono_cache_slot_t s_cache[PICO_MONO_CACHE_SLOTS];
static uint32_t s_lru_seq;

esp_err_t pico_bridge_cache_init(void)
{
    for (int i = 0; i < PICO_MONO_CACHE_SLOTS; i++) {
        if (!s_cache[i].buf) {
            s_cache[i].buf = heap_caps_malloc(BSP_EPD_MONO_FRAME_BYTES, MALLOC_CAP_SPIRAM);
            if (!s_cache[i].buf) return ESP_ERR_NO_MEM;
        }
        s_cache[i].valid = false;
    }
    return ESP_OK;
}

void pico_bridge_cache_clear(void)
{
    for (int i = 0; i < PICO_MONO_CACHE_SLOTS; i++) {
        s_cache[i].valid = false;
    }
}

static void parse_state_json(const char *json, pico_bridge_state_t *out, bool check_profile)
{
    bool compat = out->compatible;
    memset(out, 0, sizeof(*out));
    out->online = true;
    out->protocol_version = 1;
    snprintf(out->mode, sizeof(out->mode), "idle");
    snprintf(out->shelf, sizeof(out->shelf), "crate");

    mini_json_get_int(json, "protocol_version", &out->protocol_version);
    mini_json_get_string(json, "mode", out->mode, sizeof(out->mode));
    mini_json_get_bool(json, "playing", &out->playing);
    mini_json_get_string(json, "shelf", out->shelf, sizeof(out->shelf));
    mini_json_get_int(json, "album_index", &out->album_index);
    mini_json_get_int(json, "album_count", &out->album_count);
    mini_json_get_int(json, "frame_ver", &out->frame_ver);

    if (check_profile) {
        out->compatible = mini_json_array_contains_string(json, "profiles", PICO_DISPLAY_PROFILE);
    } else {
        out->compatible = compat;
    }
}

static esp_err_t http_request_json(const pico_wifi_cfg_t *cfg, const char *path,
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
        esp_http_client_fetch_headers(client);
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

static esp_err_t frame_http_event_handler(esp_http_client_event_t *evt)
{
    if (evt->event_id == HTTP_EVENT_ON_HEADER && evt->user_data && evt->header_key && evt->header_value) {
        frame_hdr_check_t *ctx = (frame_hdr_check_t *)evt->user_data;
        if (strcasecmp(evt->header_key, "X-Display-Profile") == 0) {
            ctx->saw_profile_hdr = true;
            ctx->profile_match = (strcmp(evt->header_value, PICO_DISPLAY_PROFILE) == 0);
        }
    }
    return ESP_OK;
}

static esp_err_t http_fetch_binary(const pico_wifi_cfg_t *cfg, const char *path,
                                     uint8_t *dst_buf, size_t expected_bytes)
{
    char url[256];
    snprintf(url, sizeof(url), "http://%s:%u%s", cfg->host, cfg->port, path);

    frame_hdr_check_t hdr_ctx = {0};
    esp_http_client_config_t hcfg = {
        .url = url,
        .timeout_ms = 8000,
        .method = HTTP_METHOD_GET,
        .event_handler = frame_http_event_handler,
        .user_data = &hdr_ctx,
    };
    esp_http_client_handle_t client = esp_http_client_init(&hcfg);
    if (!client) return ESP_ERR_NO_MEM;

    esp_err_t err = esp_http_client_open(client, 0);
    if (err == ESP_OK) {
        int64_t clen = esp_http_client_fetch_headers(client);
        int status = esp_http_client_get_status_code(client);
        if (status != 200) {
            err = ESP_ERR_HTTP_INVALID_TRANSPORT;
        } else if (hdr_ctx.saw_profile_hdr && !hdr_ctx.profile_match) {
            ESP_LOGW(TAG, "Profile header mismatch on %s", path);
            err = ESP_ERR_NOT_SUPPORTED;
        } else if (clen > 0 && (size_t)clen != expected_bytes) {
            ESP_LOGW(TAG, "Content-Length mismatch %lld != %u on %s",
                     (long long)clen, (unsigned)expected_bytes, path);
            err = ESP_ERR_INVALID_SIZE;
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

esp_err_t pico_bridge_poll_health(const pico_wifi_cfg_t *cfg, pico_bridge_state_t *out)
{
    char resp[1024] = {0};
    esp_err_t err = http_request_json(cfg, "/api/health", NULL, resp, sizeof(resp));
    if (err != ESP_OK) {
        if (out) {
            out->online = false;
            out->compatible = false;
        }
        return err;
    }

    pico_bridge_state_t local = {0};
    parse_state_json(resp, &local, true);
    if (out) *out = local;

    if (!local.compatible) {
        ESP_LOGW(TAG, "Bridge online but missing profile '%s' (protocol=%d)",
                 PICO_DISPLAY_PROFILE, local.protocol_version);
        return ESP_ERR_NOT_SUPPORTED;
    }
    return ESP_OK;
}

esp_err_t pico_bridge_send_cmd(const pico_wifi_cfg_t *cfg,
                               const char *action,
                               const char *shelf,
                               int album_index,
                               const char *posture,
                               bool battery_valid,
                               uint8_t battery_pct,
                               bool ext_pwr,
                               pico_bridge_state_t *out)
{
    char body[288];
    if (battery_valid) {
        snprintf(body, sizeof(body),
                 "{\"action\":\"%s\",\"shelf\":\"%s\",\"album_index\":%d,"
                 "\"posture\":\"%s\",\"battery_pct\":%u,\"ext_pwr\":%s}",
                 action ? action : "heartbeat",
                 shelf ? shelf : "crate",
                 album_index,
                 posture ? posture : "unknown",
                 battery_pct,
                 ext_pwr ? "true" : "false");
    } else {
        snprintf(body, sizeof(body),
                 "{\"action\":\"%s\",\"shelf\":\"%s\",\"album_index\":%d,"
                 "\"posture\":\"%s\",\"ext_pwr\":%s}",
                 action ? action : "heartbeat",
                 shelf ? shelf : "crate",
                 album_index,
                 posture ? posture : "unknown",
                 ext_pwr ? "true" : "false");
    }

    char resp[1024] = {0};
    esp_err_t err = http_request_json(cfg, "/api/cmd", body, resp, sizeof(resp));
    if (err != ESP_OK) {
        if (out) out->online = false;
        return err;
    }
    if (out) parse_state_json(resp, out, false);
    return ESP_OK;
}

esp_err_t pico_bridge_fetch_current_gray16(const pico_wifi_cfg_t *cfg,
                                           bool landscape,
                                           uint8_t *dst_415872)
{
    char path[128];
    snprintf(path, sizeof(path), "/api/frame/current?profile=%s&fmt=gray16&orient=%s",
             PICO_DISPLAY_PROFILE, landscape ? "landscape" : "portrait");
    return http_fetch_binary(cfg, path, dst_415872, BSP_EPD_GRAY16_FRAME_BYTES);
}

esp_err_t pico_bridge_fetch_shelf_mono(const pico_wifi_cfg_t *cfg,
                                       const char *shelf,
                                       int album_index,
                                       bool landscape,
                                       uint8_t *dst_103968)
{
    const char *sh = shelf ? shelf : "crate";
    for (int i = 0; i < PICO_MONO_CACHE_SLOTS; i++) {
        if (s_cache[i].valid &&
            s_cache[i].album_index == album_index &&
            s_cache[i].landscape == landscape &&
            strcmp(s_cache[i].shelf, sh) == 0) {
            s_cache[i].seq = ++s_lru_seq;
            memcpy(dst_103968, s_cache[i].buf, BSP_EPD_MONO_FRAME_BYTES);
            return ESP_OK;
        }
    }

    char path[160];
    snprintf(path, sizeof(path), "/api/shelf/%s/%d/frame?profile=%s&fmt=mono&orient=%s",
             sh, album_index, PICO_DISPLAY_PROFILE, landscape ? "landscape" : "portrait");
    esp_err_t err = http_fetch_binary(cfg, path, dst_103968, BSP_EPD_MONO_FRAME_BYTES);
    if (err != ESP_OK) return err;

    int victim = 0;
    uint32_t oldest = UINT32_MAX;
    for (int i = 0; i < PICO_MONO_CACHE_SLOTS; i++) {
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
        memcpy(s_cache[victim].buf, dst_103968, BSP_EPD_MONO_FRAME_BYTES);
    }
    return ESP_OK;
}
