#include "bridge_client.h"

#include <stdio.h>
#include <string.h>

#include "bsp_epd.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_random.h"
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
static int s_shelf_ver;
static esp_http_client_handle_t s_http;
static char s_http_host[65];
static uint16_t s_http_port;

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

void bridge_client_deinit(void)
{
    if (s_http) {
        esp_http_client_close(s_http);
        esp_http_client_cleanup(s_http);
        s_http = NULL;
        s_http_host[0] = '\0';
        s_http_port = 0;
    }
}

static esp_err_t ensure_http_client(const sticky_wifi_cfg_t *cfg, const char *path,
                                    const char *post_body, int timeout_ms)
{
    if (s_http && (strcmp(s_http_host, cfg->host) != 0 || s_http_port != cfg->port)) {
        bridge_client_deinit();
    }

    char url[224];
    snprintf(url, sizeof(url), "http://%s:%u%s", cfg->host, cfg->port, path);

    if (!s_http) {
        esp_http_client_config_t hcfg = {
            .url = url,
            .timeout_ms = timeout_ms,
            .method = post_body ? HTTP_METHOD_POST : HTTP_METHOD_GET,
            .keep_alive_enable = true,
            .keep_alive_idle = 30,
            .keep_alive_interval = 5,
            .keep_alive_count = 3,
        };
        s_http = esp_http_client_init(&hcfg);
        if (!s_http) return ESP_ERR_NO_MEM;
        snprintf(s_http_host, sizeof(s_http_host), "%s", cfg->host);
        s_http_port = cfg->port;
    } else {
        esp_http_client_set_url(s_http, url);
        esp_http_client_set_method(s_http, post_body ? HTTP_METHOD_POST : HTTP_METHOD_GET);
        esp_http_client_set_timeout_ms(s_http, timeout_ms);
    }

    if (post_body) {
        esp_http_client_set_header(s_http, "Content-Type", "application/json");
    } else {
        esp_http_client_delete_header(s_http, "Content-Type");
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

static esp_err_t http_perform(const sticky_wifi_cfg_t *cfg,
                              const char *path,
                              const char *post_body,
                              int timeout_ms,
                              uint8_t *out_buf,
                              size_t out_cap,
                              size_t exact_bytes,
                              bool null_terminate)
{
    for (int attempt = 0; attempt < 2; attempt++) {
        esp_err_t err = ensure_http_client(cfg, path, post_body, timeout_ms);
        if (err != ESP_OK) return err;

        int write_len = post_body ? (int)strlen(post_body) : 0;
        err = esp_http_client_open(s_http, write_len);
        if (err == ESP_OK && write_len > 0) {
            int w = esp_http_client_write(s_http, post_body, write_len);
            if (w < 0) err = ESP_FAIL;
        }
        if (err == ESP_OK) {
            int clen = esp_http_client_fetch_headers(s_http);
            if (clen < 0) {
                err = ESP_FAIL;
            }
        }
        if (err == ESP_OK) {
            int status = esp_http_client_get_status_code(s_http);
            if (status != 200) {
                drain_remaining(s_http);
                return ESP_ERR_HTTP_INVALID_TRANSPORT;
            }
            size_t total = 0;
            size_t max_read = null_terminate ? (out_cap - 1) : out_cap;
            while (total < max_read) {
                int r = esp_http_client_read(s_http, (char *)(out_buf + total), (int)(max_read - total));
                if (r < 0) {
                    err = ESP_FAIL;
                    break;
                }
                if (r == 0) break;
                total += (size_t)r;
            }
            if (err == ESP_OK) {
                if (null_terminate) {
                    out_buf[total] = '\0';
                }
                drain_remaining(s_http);
                if (exact_bytes > 0 && total != exact_bytes) {
                    ESP_LOGW(TAG, "Short binary read %u/%u from %s",
                             (unsigned)total, (unsigned)exact_bytes, path);
                    err = ESP_ERR_INVALID_SIZE;
                } else {
                    return ESP_OK;
                }
            }
        }

        /* Keep-Alive socket may have been closed by peer; reset and retry once. */
        bridge_client_deinit();
        if (attempt == 1) return err;
    }
    return ESP_FAIL;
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
    mini_json_get_int(json, "track_index", &out->track_index);
    mini_json_get_int(json, "track_count", &out->track_count);
    mini_json_get_int(json, "frame_ver", &out->frame_ver);
    mini_json_get_int(json, "shelf_ver", &out->shelf_ver);
    if (out->shelf_ver != s_shelf_ver) {
        bridge_cache_clear();
        s_shelf_ver = out->shelf_ver;
    }
}

esp_err_t bridge_client_poll_health(const sticky_wifi_cfg_t *cfg, bridge_state_t *out)
{
    char resp[1024] = {0};
    esp_err_t err = http_perform(cfg, "/api/health", NULL, 2500,
                                 (uint8_t *)resp, sizeof(resp), 0, true);
    if (err != ESP_OK) {
        if (out) out->online = false;
        return err;
    }
    if (out) parse_state_json(resp, out);
    return ESP_OK;
}

static esp_err_t send_cmd_json(const sticky_wifi_cfg_t *cfg,
                               const char *action,
                               const char *shelf,
                               int album_index,
                               const char *posture,
                               uint8_t battery_pct,
                               bool ext_pwr,
                               const char *extra_fields,
                               bridge_state_t *out)
{
    char revision[32] = {0};
    if (s_shelf_ver > 0) {
        snprintf(revision, sizeof(revision), ",\"shelf_ver\":%d", s_shelf_ver);
    }
    /* http_perform() may resend this body; cmd_id lets the bridge run the command only once. */
    char body[320];
    snprintf(body, sizeof(body),
             "{\"action\":\"%s\",\"shelf\":\"%s\",\"album_index\":%d,"
             "\"posture\":\"%s\",\"battery_pct\":%u,\"ext_pwr\":%s%s%s,\"cmd_id\":\"%08lx\"}",
             action ? action : "heartbeat",
             shelf ? shelf : "crate",
             album_index,
             posture ? posture : "unknown",
             battery_pct,
             ext_pwr ? "true" : "false", revision,
             extra_fields ? extra_fields : "", (unsigned long)esp_random());

    char resp[1024] = {0};
    esp_err_t err = http_perform(cfg, "/api/cmd", body, 2500,
                                 (uint8_t *)resp, sizeof(resp), 0, true);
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
    return send_cmd_json(cfg, action, shelf, album_index, posture, battery_pct, ext_pwr, NULL, out);
}

esp_err_t bridge_client_select_album(const sticky_wifi_cfg_t *cfg,
                                     const char *shelf,
                                     int album_index,
                                     const char *posture,
                                     bool autoplay,
                                     uint8_t battery_pct,
                                     bool ext_pwr,
                                     bridge_state_t *out)
{
    return send_cmd_json(cfg, "select_album", shelf, album_index, posture, battery_pct, ext_pwr,
                         autoplay ? ",\"autoplay\":true" : ",\"autoplay\":false", out);
}

esp_err_t bridge_client_play_track(const sticky_wifi_cfg_t *cfg,
                                   int album_index,
                                   int track_index,
                                   const char *posture,
                                   uint8_t battery_pct,
                                   bool ext_pwr,
                                   bridge_state_t *out)
{
    char extra[32];
    snprintf(extra, sizeof(extra), ",\"track_index\":%d", track_index);
    return send_cmd_json(cfg, "play_track", "crate", album_index, posture, battery_pct, ext_pwr, extra, out);
}

esp_err_t bridge_client_fetch_current_mono(const sticky_wifi_cfg_t *cfg,
                                           bool landscape,
                                           uint8_t *dst_48k)
{
    char path[96];
    snprintf(path, sizeof(path), "/api/frame/current?fmt=mono&orient=%s",
             landscape ? "landscape" : "portrait");
    return http_perform(cfg, path, NULL, 5000,
                        dst_48k, BSP_EPD_FRAME_BYTES, BSP_EPD_FRAME_BYTES, false);
}

esp_err_t bridge_client_fetch_current_gray4(const sticky_wifi_cfg_t *cfg,
                                            bool landscape,
                                            uint8_t *dst_96k)
{
    char path[96];
    snprintf(path, sizeof(path), "/api/frame/current?fmt=gray4&orient=%s",
             landscape ? "landscape" : "portrait");
    return http_perform(cfg, path, NULL, 5000,
                        dst_96k, BSP_EPD_GRAY4_FRAME_BYTES, BSP_EPD_GRAY4_FRAME_BYTES, false);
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

    char revision[32] = {0};
    if (s_shelf_ver > 0) {
        snprintf(revision, sizeof(revision), "&shelf_ver=%d", s_shelf_ver);
    }
    char path[192];
    snprintf(path, sizeof(path), "/api/shelf/%s/%d/frame?fmt=mono&orient=%s%s",
             sh, album_index, landscape ? "landscape" : "portrait", revision);
    esp_err_t err = http_perform(cfg, path, NULL, 5000,
                                 dst_48k, BSP_EPD_FRAME_BYTES, BSP_EPD_FRAME_BYTES, false);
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
