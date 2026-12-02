// The panel: GET /app (a page) and GET /api/state (JSON). Both only read, so
// they need no token, like GET / and /log. tr_ota checks the Host header.
#include "web.h"
#include <stdio.h>
#include <string.h>
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "screen.h"
#include "sdkconfig.h"
#include "tr_stick.h"
#include "tr_ota.h"

extern const char panel_start[] asm("_binary_panel_html_start");

static esp_err_t app_get(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, panel_start);
}

// A JSON string with no quote or backslash in it: the network name comes
// from outside.
static void json_str(char *out, size_t size, const char *in)
{
    size_t o = 0;
    for (; *in && o + 3 < size; in++) {
        unsigned char c = (unsigned char)*in;
        if (c == '"' || c == '\\') {
            out[o++] = '\\';
            out[o++] = c;
        } else if (c >= 0x20) {
            out[o++] = c;
        }
    }
    out[o] = '\0';
}

static esp_err_t state_get(httpd_req_t *req)
{
    stick_state_t s;
    stick_get(&s);

    char ssid[70] = "", ip[16] = "", mac[18] = "";
    int rssi = 0, channel = 0;
    bool online = false;
    wifi_ap_record_t ap;
    esp_netif_ip_info_t info = {0};
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        json_str(ssid, sizeof ssid, (const char *)ap.ssid);
        rssi = ap.rssi;
        channel = ap.primary;
        online = sta && esp_netif_get_ip_info(sta, &info) == ESP_OK && info.ip.addr;
        if (online) {
            snprintf(ip, sizeof ip, IPSTR, IP2STR(&info.ip));
        }
    }
    uint8_t m[6];
    if (esp_wifi_get_mac(WIFI_IF_STA, m) == ESP_OK) {
        snprintf(mac, sizeof mac, "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4],
                 m[5]);
    }
    const esp_app_desc_t *app = esp_app_get_description();

    // Static: off the web server's 4 KB stack. It serves one request at a time.
    static char json[1200];
    int n = snprintf(
        json, sizeof json,
        "{\"ok\":%s,\"battery_mv\":%d,\"battery_pct\":%d,\"vin_mv\":%d,\"source\":\"%s\",\"source_"
        "bits\":%u,"
        "\"charging\":%s,\"imu\":{\"ok\":%s,\"accel\":[%.3f,%.3f,%.3f],\"gyro\":[%.1f,%.1f,%.1f],"
        "\"temp\":%.1f,"
        "\"rotation\":%d},\"keys\":[{\"down\":%s,\"presses\":%lu},{\"down\":%s,\"presses\":%lu}],"
        "\"screen\":\"%s\","
        "\"wifi\":{\"online\":%s,\"ssid\":\"%s\",\"rssi\":%d,\"channel\":%d,\"ip\":\"%s\",\"mac\":"
        "\"%s\","
        "\"host\":\"" CONFIG_TR_OTA_HOSTNAME ".local\"},"
        "\"system\":{\"version\":\"%s\",\"built\":\"%s "
        "%s\",\"idf\":\"%s\",\"slot\":\"%s\",\"slot_state\":\"%s\","
        "\"last_restart\":\"%s\",\"uptime_s\":%lld,\"heap_free\":%u,\"heap_min\":%u,\"internal_"
        "free\":%u}}",
        s.ok ? "true" : "false", s.battery_mv, s.battery_pct, s.vin_mv, stick_source_name(s.source),
        s.src_bits, s.charging ? "true" : "false", s.imu_ok ? "true" : "false", s.accel[0],
        s.accel[1], s.accel[2], s.gyro[0], s.gyro[1], s.gyro[2], s.imu_temp, s.rotation * 90,
        s.key_down[0] ? "true" : "false", (unsigned long)s.key_presses[0],
        s.key_down[1] ? "true" : "false", (unsigned long)s.key_presses[1], screen_mode(),
        online ? "true" : "false", ssid, rssi, channel, ip, mac, app->version, app->date, app->time,
        app->idf_ver, esp_ota_get_running_partition()->label, tr_ota_state(), tr_ota_last_restart(),
        esp_timer_get_time() / 1000000, (unsigned)esp_get_free_heap_size(),
        (unsigned)esp_get_minimum_free_heap_size(),
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    if (n < 0 || n >= (int)sizeof json) {
        tr_ota_send_error(req, "500 Internal Server Error", "state too long\n");
        return ESP_OK;
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, json, n);
}

esp_err_t web_start(void)
{
    static const httpd_uri_t uris[] = {
        {.uri = "/app", .method = HTTP_GET, .handler = app_get},
        {.uri = "/api/state", .method = HTTP_GET, .handler = state_get},
    };
    for (size_t i = 0; i < sizeof uris / sizeof uris[0]; i++) {
        esp_err_t err = tr_ota_add_uri(&uris[i]);
        if (err != ESP_OK) {
            return err;
        }
    }
    return ESP_OK;
}
