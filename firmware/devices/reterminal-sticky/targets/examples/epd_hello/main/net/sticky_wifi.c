#include "sticky_wifi.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "mini_json.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "sticky_wifi";

#define NVS_NS              "papercrate"
#define WIFI_CONNECTED_BIT  BIT0
#define WIFI_FAIL_BIT       BIT1
#define MAX_STA_RETRIES     3

static bool s_stack_ready;
static EventGroupHandle_t s_evt_grp;
static esp_netif_t *s_sta_netif;
static esp_netif_t *s_ap_netif;
static int s_retries;
static bool s_connected;
static char s_ip_str[20] = "0.0.0.0";

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        s_connected = false;
        snprintf(s_ip_str, sizeof(s_ip_str), "0.0.0.0");
        if (s_retries < MAX_STA_RETRIES) {
            s_retries++;
            ESP_LOGW(TAG, "STA disconnected, retry %d/%d", s_retries, MAX_STA_RETRIES);
            esp_wifi_connect();
        } else if (s_evt_grp) {
            xEventGroupSetBits(s_evt_grp, WIFI_FAIL_BIT);
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)data;
        snprintf(s_ip_str, sizeof(s_ip_str), IPSTR, IP2STR(&event->ip_info.ip));
        s_retries = 0;
        s_connected = true;
        ESP_LOGI(TAG, "STA got IP: %s", s_ip_str);
        if (s_evt_grp) {
            xEventGroupSetBits(s_evt_grp, WIFI_CONNECTED_BIT);
        }
    }
}

static esp_err_t ensure_wifi_stack(void)
{
    if (s_stack_ready) return ESP_OK;

    ESP_ERROR_CHECK(esp_netif_init());
    esp_err_t ev = esp_event_loop_create_default();
    if (ev != ESP_OK && ev != ESP_ERR_INVALID_STATE) return ev;

    s_sta_netif = esp_netif_create_default_wifi_sta();
    s_ap_netif = esp_netif_create_default_wifi_ap();
    s_evt_grp = xEventGroupCreate();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, NULL));

    s_stack_ready = true;
    return ESP_OK;
}

esp_err_t sticky_wifi_init_nvs(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    return err;
}

esp_err_t sticky_wifi_load_config(sticky_wifi_cfg_t *out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    out->port = 8787;

    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READONLY, &h);
    if (err != ESP_OK) return err;

    size_t l_ssid = sizeof(out->ssid);
    size_t l_pass = sizeof(out->pass);
    size_t l_host = sizeof(out->host);
    nvs_get_str(h, "ssid", out->ssid, &l_ssid);
    nvs_get_str(h, "pass", out->pass, &l_pass);
    nvs_get_str(h, "host", out->host, &l_host);
    uint16_t port = 8787;
    if (nvs_get_u16(h, "port", &port) == ESP_OK && port > 0) {
        out->port = port;
    }
    nvs_close(h);

    out->valid = (out->ssid[0] != '\0' && out->host[0] != '\0');
    return out->valid ? ESP_OK : ESP_ERR_NOT_FOUND;
}

esp_err_t sticky_wifi_save_config(const sticky_wifi_cfg_t *cfg)
{
    if (!cfg || cfg->ssid[0] == '\0' || cfg->host[0] == '\0') return ESP_ERR_INVALID_ARG;
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;

    err = nvs_set_str(h, "ssid", cfg->ssid);
    if (err == ESP_OK) err = nvs_set_str(h, "pass", cfg->pass);
    if (err == ESP_OK) err = nvs_set_str(h, "host", cfg->host);
    if (err == ESP_OK) err = nvs_set_u16(h, "port", cfg->port ? cfg->port : 8787);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

esp_err_t sticky_wifi_clear_config(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    nvs_erase_all(h);
    err = nvs_commit(h);
    nvs_close(h);
    return err;
}

void sticky_wifi_set_power_save(bool ext_power)
{
    if (!s_stack_ready) return;
    esp_wifi_set_ps(ext_power ? WIFI_PS_NONE : WIFI_PS_MIN_MODEM);
}

esp_err_t sticky_wifi_connect(const sticky_wifi_cfg_t *cfg, bool ext_power)
{
    if (!cfg || !cfg->valid) return ESP_ERR_INVALID_ARG;
    ESP_ERROR_CHECK(ensure_wifi_stack());

    xEventGroupClearBits(s_evt_grp, WIFI_CONNECTED_BIT | WIFI_FAIL_BIT);
    s_retries = 0;
    s_connected = false;

    wifi_config_t sta_cfg = {0};
    strncpy((char *)sta_cfg.sta.ssid, cfg->ssid, sizeof(sta_cfg.sta.ssid) - 1);
    strncpy((char *)sta_cfg.sta.password, cfg->pass, sizeof(sta_cfg.sta.password) - 1);
    sta_cfg.sta.threshold.authmode = (cfg->pass[0] != '\0') ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;

    ESP_ERROR_CHECK(esp_wifi_stop());
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta_cfg));
    ESP_ERROR_CHECK(esp_wifi_start());
    sticky_wifi_set_power_save(ext_power);

    EventBits_t bits = xEventGroupWaitBits(
        s_evt_grp,
        WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
        pdFALSE,
        pdFALSE,
        pdMS_TO_TICKS(15000));

    if (bits & WIFI_CONNECTED_BIT) {
        return ESP_OK;
    }
    esp_wifi_stop();
    return ESP_ERR_TIMEOUT;
}

bool sticky_wifi_is_connected(void)
{
    return s_connected;
}

void sticky_wifi_get_ip(char *buf, size_t len)
{
    if (!buf || len == 0) return;
    snprintf(buf, len, "%s", s_ip_str);
}

/* ---- SoftAP HTTP Setup Portal ---- */

static const sticky_wifi_cfg_t *s_portal_existing;

static const char PORTAL_HTML_HEAD[] =
    "<!doctype html><html lang='zh-CN'><head><meta charset='utf-8'/>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'/>"
    "<title>PaperCrate Wi-Fi Setup</title>"
    "<style>body{font-family:-apple-system,sans-serif;max-width:440px;margin:24px auto;padding:0 16px;color:#111}"
    "input,select,button{width:100%;box-sizing:border-box;padding:10px;margin:6px 0 14px;font-size:16px;border:1px solid #bbb;border-radius:8px}"
    "button{background:#111;color:#fff;border:0;font-weight:600}h2{margin-bottom:4px}.hint{color:#666;font-size:13px;margin-bottom:16px}</style>"
    "</head><body><h2>PaperCrate 配网</h2>"
    "<div class='hint'>仅支持 2.4 GHz Wi-Fi · 请同时填写 Mac 后台 IP</div>"
    "<form method='POST' action='/save'>"
    "<label>附近 Wi-Fi（可选）</label>"
    "<select id='apList' onchange=\"if(this.value)document.getElementById('ssid').value=this.value\"><option value=''>正在扫描...</option></select>"
    "<label>2.4 GHz Wi-Fi 名称 (SSID)</label>"
    "<input id='ssid' name='ssid' required value='";

static const char PORTAL_HTML_MID[] =
    "'/><label>Wi-Fi 密码（开放网络留空）</label><input name='pass' type='password' value=''/>"
    "<label>Mac Bridge 局域网 IP</label><input name='host' required placeholder='例如 192.168.1.100' value='";

static const char PORTAL_HTML_TAIL[] =
    "'/><label>端口</label><input name='port' type='number' value='8787'/>"
    "<button type='submit'>保存并重启连接</button></form>"
    "<script>fetch('/scan').then(r=>r.json()).then(list=>{"
    "const s=document.getElementById('apList');"
    "s.innerHTML='<option value=\"\">-- 选择扫描到的 Wi-Fi --</option>'+list.map(x=>`<option value=\"${x.ssid}\">${x.ssid} (${x.rssi} dBm)</option>`).join('');"
    "}).catch(()=>{});</script></body></html>";

static esp_err_t portal_root_handler(httpd_req_t *req)
{
    const char *def_ssid = (s_portal_existing && s_portal_existing->ssid[0]) ? s_portal_existing->ssid : "";
    const char *def_host = (s_portal_existing && s_portal_existing->host[0]) ? s_portal_existing->host : "";

    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_sendstr_chunk(req, PORTAL_HTML_HEAD);
    httpd_resp_sendstr_chunk(req, def_ssid);
    httpd_resp_sendstr_chunk(req, PORTAL_HTML_MID);
    httpd_resp_sendstr_chunk(req, def_host);
    httpd_resp_sendstr_chunk(req, PORTAL_HTML_TAIL);
    httpd_resp_sendstr_chunk(req, NULL);
    return ESP_OK;
}

static esp_err_t portal_scan_handler(httpd_req_t *req)
{
    wifi_scan_config_t sc = {.show_hidden = false};
    esp_wifi_scan_start(&sc, true);
    uint16_t ap_num = 16;
    wifi_ap_record_t recs[16];
    if (esp_wifi_scan_get_ap_records(&ap_num, recs) != ESP_OK) {
        ap_num = 0;
    }

    char *json = calloc(1, 2048);
    if (!json) return httpd_resp_send_500(req);
    size_t pos = 0;
    pos += (size_t)snprintf(json + pos, 2048 - pos, "[");
    bool first = true;
    for (uint16_t i = 0; i < ap_num && pos < 1900; i++) {
        if (recs[i].ssid[0] == '\0') continue;
        char safe[33] = {0};
        size_t j = 0;
        for (size_t k = 0; recs[i].ssid[k] && j + 1 < sizeof(safe); k++) {
            char c = (char)recs[i].ssid[k];
            if (c == '"' || c == '\\') continue;
            safe[j++] = c;
        }
        pos += (size_t)snprintf(json + pos, 2048 - pos, "%s{\"ssid\":\"%s\",\"rssi\":%d}",
                                first ? "" : ",", safe, recs[i].rssi);
        first = false;
    }
    snprintf(json + pos, 2048 - pos, "]");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, json);
    free(json);
    return ESP_OK;
}

static void extract_form_field(const char *body, const char *key, char *out, size_t out_cap)
{
    if (!out || out_cap == 0) return;
    out[0] = '\0';
    size_t klen = strlen(key);
    const char *p = body;
    while (p && *p) {
        const char *amp = strchr(p, '&');
        size_t pair_len = amp ? (size_t)(amp - p) : strlen(p);
        const char *eq = memchr(p, '=', pair_len);
        if (eq && (size_t)(eq - p) == klen && strncmp(p, key, klen) == 0) {
            size_t vlen = pair_len - klen - 1;
            char *raw = malloc(vlen + 1);
            if (raw) {
                memcpy(raw, eq + 1, vlen);
                raw[vlen] = '\0';
                mini_url_decode(raw, out, out_cap);
                free(raw);
            }
            return;
        }
        p = amp ? (amp + 1) : NULL;
    }
}

static esp_err_t portal_save_handler(httpd_req_t *req)
{
    int len = req->content_len;
    if (len <= 0 || len > 512) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid form length");
        return ESP_FAIL;
    }
    char buf[513] = {0};
    int r = httpd_req_recv(req, buf, len);
    if (r <= 0) return ESP_FAIL;
    buf[r] = '\0';

    sticky_wifi_cfg_t cfg = {0};
    char port_s[16] = {0};
    extract_form_field(buf, "ssid", cfg.ssid, sizeof(cfg.ssid));
    extract_form_field(buf, "pass", cfg.pass, sizeof(cfg.pass));
    extract_form_field(buf, "host", cfg.host, sizeof(cfg.host));
    extract_form_field(buf, "port", port_s, sizeof(port_s));
    int port_i = atoi(port_s);
    cfg.port = (port_i > 0 && port_i <= 65535) ? (uint16_t)port_i : 8787;
    cfg.valid = (cfg.ssid[0] != '\0' && cfg.host[0] != '\0');

    if (!cfg.valid || sticky_wifi_save_config(&cfg) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "SSID and Mac IP required");
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "Saved config ssid='%s' host='%s:%u', restarting...", cfg.ssid, cfg.host, cfg.port);
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_sendstr(req,
        "<!doctype html><html><meta charset='utf-8'/>"
        "<body style='font-family:-apple-system,sans-serif;text-align:center;margin-top:60px'>"
        "<h2>配置已保存</h2><p>PaperCrate 正在重启并连接 Wi-Fi...</p></body></html>");

    vTaskDelay(pdMS_TO_TICKS(800));
    esp_restart();
    return ESP_OK;
}

static esp_err_t portal_captive_redirect(httpd_req_t *req)
{
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
    httpd_resp_sendstr(req, "Redirecting to setup...");
    return ESP_OK;
}

void sticky_wifi_start_portal(const sticky_wifi_cfg_t *existing)
{
    s_portal_existing = existing;
    ESP_ERROR_CHECK(ensure_wifi_stack());

    wifi_config_t ap_cfg = {
        .ap = {
            .ssid = "PaperCrate-Setup",
            .ssid_len = sizeof("PaperCrate-Setup") - 1,
            .channel = 6,
            .max_connection = 4,
            .authmode = WIFI_AUTH_OPEN,
        },
    };

    esp_wifi_stop();
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_cfg));
    ESP_ERROR_CHECK(esp_wifi_start());

    httpd_handle_t server = NULL;
    httpd_config_t hcfg = HTTPD_DEFAULT_CONFIG();
    hcfg.uri_match_fn = httpd_uri_match_wildcard;
    ESP_ERROR_CHECK(httpd_start(&server, &hcfg));

    const httpd_uri_t u_root = {.uri = "/", .method = HTTP_GET, .handler = portal_root_handler};
    const httpd_uri_t u_scan = {.uri = "/scan", .method = HTTP_GET, .handler = portal_scan_handler};
    const httpd_uri_t u_save = {.uri = "/save", .method = HTTP_POST, .handler = portal_save_handler};
    const httpd_uri_t u_any = {.uri = "/*", .method = HTTP_GET, .handler = portal_captive_redirect};

    httpd_register_uri_handler(server, &u_root);
    httpd_register_uri_handler(server, &u_scan);
    httpd_register_uri_handler(server, &u_save);
    httpd_register_uri_handler(server, &u_any);

    ESP_LOGI(TAG, "SoftAP 'PaperCrate-Setup' active at http://192.168.4.1");
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
