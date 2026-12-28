#include "pico_wifi.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mini_json.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "wifi_recovery.h"

static const char *TAG = "pico_wifi";

#define NVS_NS              "papercrate"
#define WIFI_CONNECTED_BIT  BIT0
#define WIFI_FAIL_BIT       BIT1
#define MAX_STA_RETRIES     3
#define MAX_SCAN_RECORDS    32
#define MAX_CACHE_APS       20
#define SCAN_JSON_CAP       2048

static bool s_stack_ready;
static EventGroupHandle_t s_evt_grp;
static SemaphoreHandle_t s_scan_mux;
static esp_netif_t *s_sta_netif;
static esp_netif_t *s_ap_netif;
static int s_retries;
static uint32_t s_reconnect_attempt;
static esp_timer_handle_t s_reconnect_timer;
static volatile bool s_sta_connecting; /* initial bounded attempt inside connect() */
static volatile bool s_sta_maintain;   /* keep the link alive with backoff afterwards */
static volatile bool s_connected;
static int s_low_latency = -1; /* applied power-save choice; -1 = unknown */
static char s_ip_str[20] = "0.0.0.0";

static char s_scan_cache_json[SCAN_JSON_CAP] = "[]";
static int s_scan_ap_count;
static volatile bool s_scan_in_progress;
static volatile bool s_scan_done_pending;
static int64_t s_async_scan_t0;

typedef struct {
    char ssid[33];
    int8_t rssi;
} ap_summary_t;

static void reconnect_timer_cb(void *arg)
{
    (void)arg;
    if (s_sta_maintain && !s_connected) {
        esp_wifi_connect();
    }
}

static void schedule_reconnect(void)
{
    uint32_t delay_ms = wifi_reconnect_delay_ms(s_reconnect_attempt);
    s_reconnect_attempt++;
    ESP_LOGW(TAG, "STA link down, reconnect #%u in %u ms",
             (unsigned)s_reconnect_attempt, (unsigned)delay_ms);
    esp_timer_stop(s_reconnect_timer);
    esp_timer_start_once(s_reconnect_timer, (uint64_t)delay_ms * 1000ULL);
}

static void cancel_reconnect(void)
{
    s_sta_maintain = false;
    s_reconnect_attempt = 0;
    if (s_reconnect_timer) {
        esp_timer_stop(s_reconnect_timer);
    }
}

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        if (s_sta_connecting) {
            esp_wifi_connect();
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        s_connected = false;
        snprintf(s_ip_str, sizeof(s_ip_str), "0.0.0.0");
        if (s_sta_connecting) {
            if (s_retries < MAX_STA_RETRIES) {
                s_retries++;
                ESP_LOGW(TAG, "STA disconnected, retry %d/%d", s_retries, MAX_STA_RETRIES);
                esp_wifi_connect();
            } else if (s_evt_grp) {
                xEventGroupSetBits(s_evt_grp, WIFI_FAIL_BIT);
                if (s_sta_maintain) {
                    schedule_reconnect(); /* connect() timed out while this event was handled */
                }
            }
        } else if (s_sta_maintain) {
            schedule_reconnect();
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
        s_scan_done_pending = true;
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)data;
        snprintf(s_ip_str, sizeof(s_ip_str), IPSTR, IP2STR(&event->ip_info.ip));
        s_retries = 0;
        s_reconnect_attempt = 0;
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
    (void)s_sta_netif;
    (void)s_ap_netif;
    s_evt_grp = xEventGroupCreate();
    s_scan_mux = xSemaphoreCreateMutex();
    const esp_timer_create_args_t timer_args = {
        .callback = reconnect_timer_cb,
        .name = "wifi_reconnect",
    };
    ESP_ERROR_CHECK(esp_timer_create(&timer_args, &s_reconnect_timer));

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, NULL));

    s_stack_ready = true;
    return ESP_OK;
}

static int cmp_ap_rssi_desc(const void *a, const void *b)
{
    const ap_summary_t *pa = (const ap_summary_t *)a;
    const ap_summary_t *pb = (const ap_summary_t *)b;
    return (int)pb->rssi - (int)pa->rssi;
}

static void build_scan_cache_locked(void)
{
    uint16_t ap_num = MAX_SCAN_RECORDS;
    wifi_ap_record_t *recs = calloc(MAX_SCAN_RECORDS, sizeof(wifi_ap_record_t));
    ap_summary_t *uniq = calloc(MAX_SCAN_RECORDS, sizeof(ap_summary_t));
    if (!recs || !uniq) {
        free(recs);
        free(uniq);
        return;
    }

    if (esp_wifi_scan_get_ap_records(&ap_num, recs) != ESP_OK) {
        ap_num = 0;
    }

    int uniq_cnt = 0;
    for (uint16_t i = 0; i < ap_num; i++) {
        if (recs[i].ssid[0] == '\0') continue;
        char safe[33] = {0};
        size_t j = 0;
        for (size_t k = 0; k < 32 && recs[i].ssid[k] && j + 1 < sizeof(safe); k++) {
            char c = (char)recs[i].ssid[k];
            if (c == '"' || c == '\\' || (unsigned char)c < 0x20) continue;
            safe[j++] = c;
        }
        if (safe[0] == '\0') continue;

        int found = -1;
        for (int u = 0; u < uniq_cnt; u++) {
            if (strcmp(uniq[u].ssid, safe) == 0) {
                found = u;
                break;
            }
        }
        if (found >= 0) {
            if (recs[i].rssi > uniq[found].rssi) {
                uniq[found].rssi = recs[i].rssi;
            }
        } else if (uniq_cnt < MAX_SCAN_RECORDS) {
            snprintf(uniq[uniq_cnt].ssid, sizeof(uniq[uniq_cnt].ssid), "%s", safe);
            uniq[uniq_cnt].rssi = recs[i].rssi;
            uniq_cnt++;
        }
    }

    if (uniq_cnt > 1) {
        qsort(uniq, (size_t)uniq_cnt, sizeof(ap_summary_t), cmp_ap_rssi_desc);
    }
    if (uniq_cnt > MAX_CACHE_APS) {
        uniq_cnt = MAX_CACHE_APS;
    }

    size_t pos = 0;
    pos += (size_t)snprintf(s_scan_cache_json + pos, SCAN_JSON_CAP - pos, "[");
    for (int i = 0; i < uniq_cnt && pos + 64 < SCAN_JSON_CAP; i++) {
        pos += (size_t)snprintf(s_scan_cache_json + pos, SCAN_JSON_CAP - pos,
                                "%s{\"ssid\":\"%s\",\"rssi\":%d}",
                                (i == 0) ? "" : ",", uniq[i].ssid, uniq[i].rssi);
    }
    snprintf(s_scan_cache_json + pos, SCAN_JSON_CAP - pos, "]");
    s_scan_ap_count = uniq_cnt;

    free(recs);
    free(uniq);
}

esp_err_t pico_wifi_init_nvs(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    return err;
}

esp_err_t pico_wifi_load_config(pico_wifi_cfg_t *out)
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

esp_err_t pico_wifi_save_config(const pico_wifi_cfg_t *cfg)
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

esp_err_t pico_wifi_clear_config(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    nvs_erase_all(h);
    err = nvs_commit(h);
    nvs_close(h);
    return err;
}

void pico_wifi_set_low_latency(bool enable)
{
    if (!s_stack_ready || s_low_latency == (int)enable) return;
    esp_err_t err = esp_wifi_set_ps(enable ? WIFI_PS_NONE : WIFI_PS_MAX_MODEM);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Wi-Fi PS change failed: %s", esp_err_to_name(err));
        return;
    }
    s_low_latency = (int)enable;
    ESP_LOGI(TAG, "Wi-Fi PS -> %s", enable ? "NONE" : "MAX_MODEM");
}

esp_err_t pico_wifi_connect(const pico_wifi_cfg_t *cfg)
{
    if (!cfg || !cfg->valid) return ESP_ERR_INVALID_ARG;
    ESP_ERROR_CHECK(ensure_wifi_stack());

    cancel_reconnect();
    xEventGroupClearBits(s_evt_grp, WIFI_CONNECTED_BIT | WIFI_FAIL_BIT);
    s_retries = 0;
    s_connected = false;
    s_sta_connecting = true;

    wifi_config_t sta_cfg = {0};
    size_t ssid_len = strlen(cfg->ssid);
    if (ssid_len > sizeof(sta_cfg.sta.ssid)) ssid_len = sizeof(sta_cfg.sta.ssid);
    memcpy(sta_cfg.sta.ssid, cfg->ssid, ssid_len);
    size_t pass_len = strlen(cfg->pass);
    if (pass_len > sizeof(sta_cfg.sta.password)) pass_len = sizeof(sta_cfg.sta.password);
    memcpy(sta_cfg.sta.password, cfg->pass, pass_len);
    sta_cfg.sta.threshold.authmode = (cfg->pass[0] != '\0') ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    sta_cfg.sta.listen_interval = 5;

    esp_wifi_stop();
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta_cfg));
    ESP_ERROR_CHECK(esp_wifi_start());
    s_low_latency = -1; /* the restart above may have reset it */
    pico_wifi_set_low_latency(true);

    EventBits_t bits = xEventGroupWaitBits(
        s_evt_grp,
        WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
        pdFALSE,
        pdFALSE,
        pdMS_TO_TICKS(15000));

    /* Hand over to background maintenance on success and failure alike. Set maintain first so a
     * disconnect event landing between the two writes is never dropped. */
    s_sta_maintain = true;
    s_sta_connecting = false;
    if (bits & WIFI_CONNECTED_BIT) {
        if (!s_connected) {
            schedule_reconnect(); /* link already dropped again during the handover */
        }
        return ESP_OK;
    }
    if (xEventGroupGetBits(s_evt_grp) & WIFI_FAIL_BIT) {
        schedule_reconnect(); /* bounded retries exhausted: no attempt is in flight */
    }
    return ESP_ERR_TIMEOUT;
}

void pico_wifi_stop(void)
{
    cancel_reconnect();
    s_sta_connecting = false;
    s_connected = false;
    snprintf(s_ip_str, sizeof(s_ip_str), "0.0.0.0");
    if (s_stack_ready) {
        esp_wifi_stop();
    }
}

bool pico_wifi_is_connected(void)
{
    return s_connected;
}

void pico_wifi_get_ip(char *buf, size_t len)
{
    if (!buf || len == 0) return;
    snprintf(buf, len, "%s", s_ip_str);
}

/* ---- SoftAP HTTP Setup Portal ---- */

static const pico_wifi_cfg_t *s_portal_existing;

static void escape_html_attr(const char *src, char *dst, size_t dst_cap)
{
    size_t i = 0;
    while (src && *src && i + 1 < dst_cap) {
        char c = *src++;
        if (c == '\'' || c == '"' || c == '<' || c == '>' || c == '&') continue;
        dst[i++] = c;
    }
    dst[i] = '\0';
}

static esp_err_t portal_root_handler(httpd_req_t *req)
{
    char def_ssid[40] = {0};
    char def_host[72] = {0};
    uint16_t def_port = 8787;
    if (s_portal_existing) {
        escape_html_attr(s_portal_existing->ssid, def_ssid, sizeof(def_ssid));
        escape_html_attr(s_portal_existing->host, def_host, sizeof(def_host));
        if (s_portal_existing->port > 0) def_port = s_portal_existing->port;
    }

    char *html = calloc(1, 4096);
    if (!html) return httpd_resp_send_500(req);

    int len = snprintf(
        html, 4096,
        "<!doctype html><html lang='zh-CN'><head><meta charset='utf-8'/>"
        "<meta name='viewport' content='width=device-width,initial-scale=1'/>"
        "<title>PaperCrate (Read Pico) Wi-Fi Setup</title>"
        "<style>body{font-family:-apple-system,sans-serif;max-width:440px;margin:20px auto;padding:0 16px;color:#111}"
        "input,select,button{width:100%%;box-sizing:border-box;padding:10px;margin:6px 0 12px;font-size:16px;border:1px solid #bbb;border-radius:8px}"
        "button{background:#111;color:#fff;border:0;font-weight:600;cursor:pointer}"
        "button.sec{background:#f2f2f2;color:#111;border:1px solid #ccc;width:auto;padding:8px 12px;font-size:14px;margin:0}"
        ".row{display:flex;gap:8px;align-items:center;margin:6px 0 12px}.row select{margin:0;flex:1}"
        ".chk{display:flex;align-items:center;gap:8px;font-size:14px;color:#444;margin:-6px 0 12px}.chk input{width:auto;margin:0}"
        "h2{margin-bottom:4px}.hint{color:#666;font-size:13px;margin-bottom:14px}</style></head><body>"
        "<h2>PaperCrate (小纸 Pico) 配网</h2>"
        "<div class='hint'>仅支持 2.4 GHz Wi-Fi · 请同时填写 Mac Bridge 局域网 IP</div>"
        "<form method='POST' action='/save'>"
        "<label>附近 Wi-Fi（<span id='scanStatus'>加载中...</span>）</label>"
        "<div class='row'><select id='apList' onchange=\"if(this.value)document.getElementById('ssid').value=this.value\">"
        "<option value=''>-- 选择或下方手动输入 --</option></select>"
        "<button type='button' class='sec' onclick='refreshScan()'>重新扫描</button></div>"
        "<label>2.4 GHz Wi-Fi 名称 (SSID)</label>"
        "<input id='ssid' name='ssid' required placeholder='输入或从上方选择 Wi-Fi 名称' value='%s'/>"
        "<label>Wi-Fi 密码（开放网络留空）</label>"
        "<input id='pass' name='pass' type='password' placeholder='输入 Wi-Fi 密码' value=''/>"
        "<label class='chk'><input type='checkbox' onchange=\"document.getElementById('pass').type=this.checked?'text':'password'\"/>显示密码</label>"
        "<label>Mac Bridge 局域网 IP</label>"
        "<input id='host' name='host' required placeholder='例如 192.168.11.153' value='%s'/>"
        "<label>端口</label>"
        "<input id='port' name='port' type='number' value='%u'/>"
        "<button type='submit'>保存并重启连接</button></form>"
        "<script>"
        "function renderAps(d){"
        "const s=document.getElementById('apList'),st=document.getElementById('scanStatus'),cur=s.value;"
        "const aps=d.aps||[];"
        "st.textContent=d.scanning?'扫描中...':('已发现 '+aps.length+' 个网络');"
        "s.innerHTML='<option value=\"\">-- 选择扫描到的 Wi-Fi --</option>'+aps.map(x=>`<option value=\"${x.ssid}\">${x.ssid} (${x.rssi} dBm)</option>`).join('');"
        "if(cur)s.value=cur;"
        "if(d.scanning)setTimeout(()=>loadScan(false),500);"
        "}"
        "function loadScan(ref){fetch(ref?'/scan?refresh=1':'/scan').then(r=>r.json()).then(renderAps).catch(()=>{document.getElementById('scanStatus').textContent='加载失败，可手动输入';});}"
        "function refreshScan(){document.getElementById('scanStatus').textContent='扫描中...';loadScan(true);}"
        "loadScan(false);"
        "</script></body></html>",
        def_ssid, def_host, def_port);

    httpd_resp_set_type(req, "text/html; charset=utf-8");
    esp_err_t res = (len > 0 && len < 4096) ? httpd_resp_send(req, html, len) : httpd_resp_send_500(req);
    free(html);
    return res;
}

static esp_err_t portal_scan_handler(httpd_req_t *req)
{
    char query[64] = {0};
    bool want_refresh = false;
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        if (strstr(query, "refresh=1") != NULL) {
            want_refresh = true;
        }
    }

    if (want_refresh && !s_scan_in_progress) {
        wifi_scan_config_t sc = {
            .show_hidden = false,
            .scan_type = WIFI_SCAN_TYPE_ACTIVE,
            .scan_time = {.active = {.min = 30, .max = 60}},
            .home_chan_dwell_time = 30,
        };
        s_scan_done_pending = false;
        s_async_scan_t0 = esp_timer_get_time();
        if (esp_wifi_scan_start(&sc, false) == ESP_OK) {
            s_scan_in_progress = true;
        }
    }

    char *resp = calloc(1, SCAN_JSON_CAP + 48);
    if (!resp) return httpd_resp_send_500(req);

    xSemaphoreTake(s_scan_mux, portMAX_DELAY);
    int len = snprintf(resp, SCAN_JSON_CAP + 48, "{\"scanning\":%s,\"aps\":%s}",
                       s_scan_in_progress ? "true" : "false", s_scan_cache_json);
    xSemaphoreGive(s_scan_mux);

    httpd_resp_set_type(req, "application/json");
    esp_err_t res = (len > 0) ? httpd_resp_send(req, resp, len) : httpd_resp_send_500(req);
    free(resp);
    return res;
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

    pico_wifi_cfg_t cfg = {0};
    char port_s[16] = {0};
    extract_form_field(buf, "ssid", cfg.ssid, sizeof(cfg.ssid));
    extract_form_field(buf, "pass", cfg.pass, sizeof(cfg.pass));
    extract_form_field(buf, "host", cfg.host, sizeof(cfg.host));
    extract_form_field(buf, "port", port_s, sizeof(port_s));
    int port_i = atoi(port_s);
    cfg.port = (port_i > 0 && port_i <= 65535) ? (uint16_t)port_i : 8787;
    cfg.valid = (cfg.ssid[0] != '\0' && cfg.host[0] != '\0');

    if (!cfg.valid || pico_wifi_save_config(&cfg) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "SSID and Mac IP required");
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "Saved config ssid='%s' host='%s:%u', restarting...", cfg.ssid, cfg.host, cfg.port);
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_sendstr(req,
        "<!doctype html><html><meta charset='utf-8'/>"
        "<body style='font-family:-apple-system,sans-serif;text-align:center;margin-top:60px'>"
        "<h2>配置已保存</h2><p>PaperCrate (Read Pico) 正在重启并连接 Wi-Fi...</p></body></html>");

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

void pico_wifi_start_portal(const pico_wifi_cfg_t *existing)
{
    s_portal_existing = existing;
    ESP_ERROR_CHECK(ensure_wifi_stack());

    cancel_reconnect();
    s_sta_connecting = false;
    s_scan_in_progress = false;
    s_scan_done_pending = false;

    esp_wifi_stop();
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());

    int64_t t0 = esp_timer_get_time();
    wifi_scan_config_t pre_sc = {
        .show_hidden = false,
        .scan_type = WIFI_SCAN_TYPE_ACTIVE,
        .scan_time = {.active = {.min = 30, .max = 60}},
    };
    if (esp_wifi_scan_start(&pre_sc, true) == ESP_OK) {
        xSemaphoreTake(s_scan_mux, portMAX_DELAY);
        build_scan_cache_locked();
        xSemaphoreGive(s_scan_mux);
        s_scan_done_pending = false;
        ESP_LOGI(TAG, "Fast STA pre-scan found %d unique APs in %d ms",
                 s_scan_ap_count, (int)((esp_timer_get_time() - t0) / 1000));
    }

    wifi_config_t ap_cfg = {
        .ap = {
            .ssid = "PaperCrate-Setup",
            .ssid_len = sizeof("PaperCrate-Setup") - 1,
            .channel = 6,
            .max_connection = 4,
            .authmode = WIFI_AUTH_OPEN,
        },
    };

    ESP_ERROR_CHECK(esp_wifi_stop());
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
    const bool has_config = existing && existing->valid;
    int64_t last_client_us = esp_timer_get_time();
    for (;;) {
        wifi_sta_list_t clients = {0};
        if (esp_wifi_ap_get_sta_list(&clients) == ESP_OK && clients.num > 0) {
            last_client_us = esp_timer_get_time();
        }
        uint32_t idle_ms = (uint32_t)((esp_timer_get_time() - last_client_us) / 1000);
        if (wifi_portal_should_retry(has_config, idle_ms)) {
            ESP_LOGW(TAG, "Setup portal idle; restarting to retry saved Wi-Fi");
            esp_restart();
        }
        if (s_scan_done_pending) {
            s_scan_done_pending = false;
            if (s_scan_in_progress) {
                xSemaphoreTake(s_scan_mux, portMAX_DELAY);
                build_scan_cache_locked();
                xSemaphoreGive(s_scan_mux);
                s_scan_in_progress = false;
                ESP_LOGI(TAG, "Async APSTA scan finished: %d unique APs in %d ms",
                         s_scan_ap_count, (int)((esp_timer_get_time() - s_async_scan_t0) / 1000));
            }
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}
