#include "pico_bridge_client.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "bsp_epd.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_random.h"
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
    char hash[PICO_FRAME_HASH_CAP];
} frame_hdr_check_t;

static pico_mono_cache_slot_t s_cache[PICO_MONO_CACHE_SLOTS];
static uint32_t s_lru_seq;
static int s_shelf_ver;
static esp_http_client_handle_t s_client;
static char s_client_host[64];
static uint16_t s_client_port;
static frame_hdr_check_t *s_active_hdr_ctx;

void pico_bridge_client_deinit(void)
{
    s_active_hdr_ctx = NULL;
    if (s_client) {
        esp_http_client_close(s_client);
        esp_http_client_cleanup(s_client);
        s_client = NULL;
    }
    s_client_host[0] = '\0';
    s_client_port = 0;
}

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
    mini_json_get_int(json, "track_index", &out->track_index);
    mini_json_get_int(json, "track_count", &out->track_count);
    mini_json_get_int(json, "frame_ver", &out->frame_ver);
    mini_json_get_int(json, "shelf_ver", &out->shelf_ver);
    if (out->shelf_ver != s_shelf_ver) {
        pico_bridge_cache_clear();
        s_shelf_ver = out->shelf_ver;
    }

    if (check_profile) {
        out->compatible = mini_json_array_contains_string(json, "profiles", PICO_DISPLAY_PROFILE);
    } else {
        out->compatible = compat;
    }
}

static esp_err_t frame_http_event_handler(esp_http_client_event_t *evt)
{
    if (evt->event_id == HTTP_EVENT_ON_HEADER && s_active_hdr_ctx && evt->header_key && evt->header_value) {
        if (strcasecmp(evt->header_key, "X-Display-Profile") == 0) {
            s_active_hdr_ctx->saw_profile_hdr = true;
            s_active_hdr_ctx->profile_match = (strcmp(evt->header_value, PICO_DISPLAY_PROFILE) == 0);
        } else if (strcasecmp(evt->header_key, "X-Frame-Hash") == 0 &&
                   strlen(evt->header_value) < sizeof(s_active_hdr_ctx->hash)) {
            strcpy(s_active_hdr_ctx->hash, evt->header_value);
        }
    }
    return ESP_OK;
}

static esp_err_t ensure_http_client(const pico_wifi_cfg_t *cfg, const char *path,
                                    const char *post_body, int timeout_ms,
                                    frame_hdr_check_t *hdr_ctx)
{
    if (s_client && (strcmp(s_client_host, cfg->host) != 0 || s_client_port != cfg->port)) {
        pico_bridge_client_deinit();
    }

    char url[256];
    snprintf(url, sizeof(url), "http://%s:%u%s", cfg->host, cfg->port, path);
    s_active_hdr_ctx = hdr_ctx;

    if (!s_client) {
        esp_http_client_config_t hcfg = {
            .url = url,
            .timeout_ms = timeout_ms,
            .buffer_size = 4096, /* default 512 B means ~800 socket reads per gray16 frame */
            .method = post_body ? HTTP_METHOD_POST : HTTP_METHOD_GET,
            .keep_alive_enable = true,
            .keep_alive_idle = 15,
            .keep_alive_interval = 5,
            .keep_alive_count = 3,
            .event_handler = frame_http_event_handler,
        };
        s_client = esp_http_client_init(&hcfg);
        if (!s_client) {
            s_active_hdr_ctx = NULL;
            return ESP_ERR_NO_MEM;
        }
        snprintf(s_client_host, sizeof(s_client_host), "%s", cfg->host);
        s_client_port = cfg->port;
    } else {
        esp_http_client_set_url(s_client, url);
        esp_http_client_set_method(s_client, post_body ? HTTP_METHOD_POST : HTTP_METHOD_GET);
        esp_http_client_set_timeout_ms(s_client, timeout_ms);
    }

    if (post_body) {
        esp_http_client_set_header(s_client, "Content-Type", "application/json");
    } else {
        esp_http_client_delete_header(s_client, "Content-Type");
    }
    return ESP_OK;
}

static void drain_remaining(esp_http_client_handle_t client)
{
    char scratch[128];
    while (!esp_http_client_is_complete_data_received(client)) {
        int r = esp_http_client_read(client, scratch, sizeof(scratch));
        if (r <= 0) break;
    }
}

static esp_err_t http_request_json(const pico_wifi_cfg_t *cfg, const char *path,
                                     const char *post_body, char *resp_buf, size_t resp_cap)
{
    for (int attempt = 0; attempt < 2; attempt++) {
        esp_err_t err = ensure_http_client(cfg, path, post_body, 2500, NULL);
        if (err != ESP_OK) return err;

        int write_len = post_body ? (int)strlen(post_body) : 0;
        err = esp_http_client_open(s_client, write_len);
        if (err == ESP_OK && write_len > 0) {
            int w = esp_http_client_write(s_client, post_body, write_len);
            if (w < 0) err = ESP_FAIL;
        }
        if (err == ESP_OK) {
            int64_t clen = esp_http_client_fetch_headers(s_client);
            if (clen < 0) {
                err = ESP_FAIL;
            }
        }
        if (err == ESP_OK) {
            int status = esp_http_client_get_status_code(s_client);
            if (status != 200) {
                drain_remaining(s_client);
                s_active_hdr_ctx = NULL;
                return ESP_ERR_HTTP_INVALID_TRANSPORT;
            }
            size_t total = 0;
            while (total + 1 < resp_cap) {
                int r = esp_http_client_read(s_client, resp_buf + total, (int)(resp_cap - 1 - total));
                if (r < 0) {
                    err = ESP_FAIL;
                    break;
                }
                if (r == 0) break;
                total += (size_t)r;
            }
            if (err == ESP_OK) {
                resp_buf[total] = '\0';
                if (!esp_http_client_is_complete_data_received(s_client)) {
                    drain_remaining(s_client);
                    if (!esp_http_client_is_complete_data_received(s_client)) {
                        pico_bridge_client_deinit();
                    }
                }
                s_active_hdr_ctx = NULL;
                return ESP_OK;
            }
        }

        pico_bridge_client_deinit();
    }
    return ESP_FAIL;
}

static esp_err_t http_fetch_binary(const pico_wifi_cfg_t *cfg, const char *path,
                                     uint8_t *dst_buf, size_t expected_bytes,
                                     char *hash, bool *unchanged)
{
    for (int attempt = 0; attempt < 2; attempt++) {
        frame_hdr_check_t hdr_ctx = {0};
        esp_err_t err = ensure_http_client(cfg, path, NULL, 8000, &hdr_ctx);
        if (err != ESP_OK) return err;

        err = esp_http_client_open(s_client, 0);
        if (err == ESP_OK) {
            int64_t clen = esp_http_client_fetch_headers(s_client);
            if (clen < 0) {
                err = ESP_FAIL;
            } else {
                int status = esp_http_client_get_status_code(s_client);
                if (status != 200) {
                    drain_remaining(s_client);
                    s_active_hdr_ctx = NULL;
                    return ESP_ERR_HTTP_INVALID_TRANSPORT;
                }
                if (hdr_ctx.saw_profile_hdr && !hdr_ctx.profile_match) {
                    ESP_LOGW(TAG, "Profile header mismatch on %s", path);
                    drain_remaining(s_client);
                    s_active_hdr_ctx = NULL;
                    return ESP_ERR_NOT_SUPPORTED;
                }
                if (clen > 0 && (size_t)clen != expected_bytes) {
                    ESP_LOGW(TAG, "Content-Length mismatch %lld != %u on %s",
                             (long long)clen, (unsigned)expected_bytes, path);
                    drain_remaining(s_client);
                    pico_bridge_client_deinit();
                    return ESP_ERR_INVALID_SIZE;
                }

                if (hash && hash[0] != '\0' && strcmp(hash, hdr_ctx.hash) == 0) {
                    /* Reconnecting is far cheaper than draining a 416 KB body we already show. */
                    pico_bridge_client_deinit();
                    *unchanged = true;
                    return ESP_OK;
                }

                size_t total = 0;
                while (total < expected_bytes) {
                    int r = esp_http_client_read(s_client, (char *)(dst_buf + total), (int)(expected_bytes - total));
                    if (r < 0) {
                        err = ESP_FAIL;
                        break;
                    }
                    if (r == 0) break;
                    total += (size_t)r;
                }
                if (err == ESP_OK && total == expected_bytes) {
                    drain_remaining(s_client);
                    s_active_hdr_ctx = NULL;
                    if (hash) strcpy(hash, hdr_ctx.hash);
                    return ESP_OK;
                }
                if (err == ESP_OK) {
                    ESP_LOGW(TAG, "Short binary read %u/%u from %s",
                             (unsigned)total, (unsigned)expected_bytes, path);
                    err = ESP_ERR_INVALID_SIZE;
                }
            }
        }

        pico_bridge_client_deinit();
        if (attempt == 1) {
            return err;
        }
    }
    return ESP_FAIL;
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

static esp_err_t send_cmd_json(const pico_wifi_cfg_t *cfg,
                               const char *action,
                               const char *shelf,
                               int album_index,
                               const char *posture,
                               bool battery_valid,
                               uint8_t battery_pct,
                               bool ext_pwr,
                               const char *extra_fields,
                               pico_bridge_state_t *out)
{
    char revision[32] = {0};
    if (s_shelf_ver > 0) {
        snprintf(revision, sizeof(revision), ",\"shelf_ver\":%d", s_shelf_ver);
    }
    char battery[8] = "null";
    if (battery_valid) {
        snprintf(battery, sizeof(battery), "%u", (unsigned)battery_pct);
    }
    /* http_request_json() may resend this body; cmd_id lets the bridge run the command only once. */
    char body[320];
    snprintf(body, sizeof(body),
             "{\"action\":\"%s\",\"shelf\":\"%s\",\"album_index\":%d,"
             "\"posture\":\"%s\",\"battery_pct\":%s,\"ext_pwr\":%s%s%s,\"cmd_id\":\"%08lx\"}",
             action ? action : "heartbeat",
             shelf ? shelf : "crate",
             album_index,
             posture ? posture : "unknown",
             battery, ext_pwr ? "true" : "false", revision,
             extra_fields ? extra_fields : "", (unsigned long)esp_random());

    char resp[1024] = {0};
    esp_err_t err = http_request_json(cfg, "/api/cmd", body, resp, sizeof(resp));
    if (err != ESP_OK) {
        if (out) out->online = false;
        return err;
    }
    if (out) parse_state_json(resp, out, false);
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
    return send_cmd_json(cfg, action, shelf, album_index, posture,
                         battery_valid, battery_pct, ext_pwr, NULL, out);
}

esp_err_t pico_bridge_select_album(const pico_wifi_cfg_t *cfg,
                                   const char *shelf,
                                   int album_index,
                                   const char *posture,
                                   bool autoplay,
                                   bool battery_valid,
                                   uint8_t battery_pct,
                                   bool ext_pwr,
                                   pico_bridge_state_t *out)
{
    return send_cmd_json(cfg, "select_album", shelf, album_index, posture,
                         battery_valid, battery_pct, ext_pwr,
                         autoplay ? ",\"autoplay\":true" : ",\"autoplay\":false", out);
}

esp_err_t pico_bridge_play_track(const pico_wifi_cfg_t *cfg,
                                 int album_index,
                                 int track_index,
                                 const char *posture,
                                 bool battery_valid,
                                 uint8_t battery_pct,
                                 bool ext_pwr,
                                 pico_bridge_state_t *out)
{
    char extra[32];
    snprintf(extra, sizeof(extra), ",\"track_index\":%d", track_index);
    return send_cmd_json(cfg, "play_track", "crate", album_index, posture,
                         battery_valid, battery_pct, ext_pwr, extra, out);
}

esp_err_t pico_bridge_fetch_current_gray16(const pico_wifi_cfg_t *cfg,
                                           bool landscape,
                                           uint8_t *dst_415872,
                                           char hash[PICO_FRAME_HASH_CAP],
                                           bool *unchanged)
{
    *unchanged = false;
    char path[128];
    snprintf(path, sizeof(path), "/api/frame/current?profile=%s&fmt=gray16&orient=%s",
             PICO_DISPLAY_PROFILE, landscape ? "landscape" : "portrait");
    return http_fetch_binary(cfg, path, dst_415872, BSP_EPD_GRAY16_FRAME_BYTES, hash, unchanged);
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

    char revision[32] = {0};
    if (s_shelf_ver > 0) {
        snprintf(revision, sizeof(revision), "&shelf_ver=%d", s_shelf_ver);
    }
    char path[192];
    snprintf(path, sizeof(path), "/api/shelf/%s/%d/frame?profile=%s&fmt=mono&orient=%s%s",
             sh, album_index, PICO_DISPLAY_PROFILE, landscape ? "landscape" : "portrait", revision);
    esp_err_t err = http_fetch_binary(cfg, path, dst_103968, BSP_EPD_MONO_FRAME_BYTES, NULL, NULL);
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
