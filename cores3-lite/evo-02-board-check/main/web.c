// The CoreS3 Lite's own page, in place of tr_web (whose page is StackChan's:
// head, servos, side LEDs, head touch). Only what the Lite has.
//
//   GET /app          the page (panel.html)
//   GET /api/state    JSON: power, distance, last touch, key presses, backlight,
//                     Wi-Fi, system, and tr_board's sensor lines
//   GET /i2c          the chips on the internal bus and on port A
//   GET /camera.jpg   one 320 x 240 picture (token)
//
// The first three only read, so they need no token, like GET / and /log.
// The camera needs it: a picture of the room is private.
#include "web.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "img_converters.h"
#include "parts.h"
#include "power.h"
#include "test.h"
#include "sdkconfig.h"
#include "tr_board.h"
#include "tr_ota.h"

extern const char panel_start[] asm("_binary_panel_html_start");

static esp_err_t app_get(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, panel_start);
}

// Copy text into a JSON string: quotes and backslashes escaped, control
// characters dropped, and each newline as a separator between list items.
static int json_lines(char *out, size_t size, const char *in)
{
    size_t o = 0;
    out[o++] = '[';
    out[o++] = '"';
    for (; *in && o + 6 < size; in++) {
        const unsigned char c = (unsigned char)*in;
        if (c == '\n') {
            if (in[1]) {
                memcpy(out + o, "\",\"", 3);
                o += 3;
            }
        } else if (c == '"' || c == '\\') {
            out[o++] = '\\';
            out[o++] = c;
        } else if (c >= 0x20) {
            out[o++] = c;
        }
    }
    out[o++] = '"';
    out[o++] = ']';
    out[o] = '\0';
    return (int)o;
}

static esp_err_t state_get(httpd_req_t *req)
{
    // Static: off the web server's 4 KB stack. It serves one request at a time.
    static char sensors[1024], lines[1400], json[2400];
    tr_sensors_status(sensors, sizeof(sensors));
    // Drop StackChan's head touch, which the Lite has not, and the screen
    // touch of this instant: the page shows the last touch instead.
    static const char *drop[] = {"head touch:", "screen touch:"};
    for (size_t d = 0; d < sizeof(drop) / sizeof(drop[0]); d++) {
        char *line = strstr(sensors, drop[d]);
        if (!line) {
            continue;
        }
        char *end = strchr(line, '\n');
        if (end) {
            memmove(line, end + 1, strlen(end + 1) + 1);
        } else {
            *line = '\0';
        }
    }
    json_lines(lines, sizeof(lines), sensors);

    tr_power_t p = {0};
    const bool power = tr_power_read(&p) == ESP_OK;
    int mm = -1;
    const bool tof = tr_tof_read(&mm) == ESP_OK;
    int short_presses = 0, long_presses = 0;
    parts_key_presses(&short_presses, &long_presses);
    // Port A's 5 V: BUS_OUT_EN (AW9523 P0_1) and BOOST_EN (P1_7) both high.
    uint8_t p0 = 0, p1 = 0;
    const bool port5v = tr_board_reg_read(0x58, 0x02, &p0) == ESP_OK &&
                        tr_board_reg_read(0x58, 0x03, &p1) == ESP_OK && (p0 & 0x02) && (p1 & 0x80);
    power_state_t pw;
    power_get(&pw);
    int tx, ty, touches, touch_ms;
    test_touch(&tx, &ty, &touches, &touch_ms);

    char ssid[70] = "", ip[16] = "";
    int rssi = 0;
    wifi_ap_record_t ap;
    esp_netif_ip_info_t info = {0};
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        json_lines(ssid, sizeof(ssid), (const char *)ap.ssid);
        rssi = ap.rssi;
        if (sta && esp_netif_get_ip_info(sta, &info) == ESP_OK) {
            snprintf(ip, sizeof(ip), IPSTR, IP2STR(&info.ip));
        }
    }
    const esp_app_desc_t *app = esp_app_get_description();
    const int n = snprintf(
        json, sizeof(json),
        "{\"power\":{\"ok\":%s,\"battery\":%s,\"percent\":%d,\"mv\":%d,\"usb\":%s,\"usb_mv\":%d,"
        "\"state\":\"%s\"},\"distance\":{\"ok\":%s,\"mm\":%d},\"key\":{\"short\":%d,\"long\":%d},"
        "\"touch\":{\"x\":%d,\"y\":%d,\"count\":%d,\"age_ms\":%d},\"backlight\":%d,\"port5v\":%s,"
        "\"energy\":{\"screen\":%s,\"cam\":%s,\"audio\":%s,\"port\":%s,\"low\":%s},"
        "\"wifi\":{\"ssid\":%s,\"rssi\":%d,\"ip\":\"%s\",\"host\":\"" CONFIG_TR_OTA_HOSTNAME
        ".local\"},"
        "\"system\":{\"version\":\"%s\",\"built\":\"%s %s\",\"slot\":\"%s\",\"state\":\"%s\","
        "\"restart\":\"%s\",\"uptime_s\":%lld,\"heap\":%u,\"internal\":%u},\"sensors\":%s}",
        power ? "true" : "false", p.battery ? "true" : "false", p.percent, p.millivolts,
        p.usb ? "true" : "false", p.usb_mv, power ? p.state : "", tof ? "true" : "false", mm,
        short_presses, long_presses, tx, ty, touches, touch_ms, test_brightness(),
        port5v ? "true" : "false", pw.screen ? "true" : "false", pw.cam ? "true" : "false",
        pw.audio ? "true" : "false", pw.port ? "true" : "false", pw.low ? "true" : "false",
        ssid[0] ? ssid : "[\"\"]", rssi, ip, app->version, app->date, app->time,
        esp_ota_get_running_partition()->label, tr_ota_state(), tr_ota_last_restart(),
        esp_timer_get_time() / 1000000, (unsigned)esp_get_free_heap_size(),
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), lines);
    if (n < 0 || n >= (int)sizeof(json)) {
        tr_ota_send_error(req, "500 Internal Server Error", "state too long\n");
        return ESP_OK;
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, json, n);
}

static esp_err_t i2c_get(httpd_req_t *req)
{
    static const struct {
        uint8_t addr;
        const char *name;
    } known[] = {
        {0x21, "GC0308 camera"},   {0x23, "LTR553 light"},       {0x34, "AXP2101 power"},
        {0x36, "AW88298 speaker"}, {0x38, "FT6336 touch"},       {0x40, "ES7210 microphones"},
        {0x51, "BM8563 clock"},    {0x58, "AW9523 IO expander"}, {0x69, "BMI270 motion"},
    };
    uint8_t found[32];
    char line[64];
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    const int n = tr_board_scan(found, 32);
    for (int i = 0; i < n; i++) {
        const char *name = "?";
        for (size_t k = 0; k < sizeof(known) / sizeof(known[0]); k++) {
            if (known[k].addr == found[i]) {
                name = known[k].name;
            }
        }
        snprintf(line, sizeof(line), "0x%02X %s\n", found[i], name);
        httpd_resp_sendstr_chunk(req, line);
    }
    const int m = tr_board_scan_port(2, 1, found, 32); // port A: SDA G2, SCL G1
    if (m < 0) {
        httpd_resp_sendstr_chunk(req, "port A: a line is held low (a unit with no power?)\n");
    }
    for (int i = 0; i < m; i++) {
        snprintf(line, sizeof(line), "0x%02X %s, port A\n", found[i],
                 found[i] == 0x29 ? "VL53L1X distance" : "?");
        httpd_resp_sendstr_chunk(req, line);
    }
    return httpd_resp_sendstr_chunk(req, NULL);
}

static esp_err_t camera_get(httpd_req_t *req)
{
    if (!tr_ota_token_ok(req)) {
        return ESP_OK; // it has sent the 403 answer
    }
    power_state_t pw;
    power_get(&pw);
    if (!pw.cam) {
        tr_ota_send_error(req, "503 Service Unavailable", "camera turned off\n");
        return ESP_OK;
    }
    if (tr_cam_start() != ESP_OK) {
        tr_ota_send_error(req, "503 Service Unavailable", "no camera\n");
        return ESP_OK;
    }
    camera_fb_t *fb = esp_camera_fb_get();
    if (!fb) {
        tr_ota_send_error(req, "503 Service Unavailable", "no frame\n");
        return ESP_OK;
    }
    uint8_t *jpg = NULL;
    size_t len = 0;
    const bool ok = frame2jpg(fb, 80, &jpg, &len);
    esp_camera_fb_return(fb);
    if (!ok) {
        tr_ota_send_error(req, "500 Internal Server Error", "JPEG failed\n");
        return ESP_OK;
    }
    httpd_resp_set_type(req, "image/jpeg");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    const esp_err_t err = httpd_resp_send(req, (const char *)jpg, len);
    free(jpg);
    return err;
}

esp_err_t web_start(void)
{
    static const httpd_uri_t uris[] = {
        {.uri = "/app", .method = HTTP_GET, .handler = app_get},
        {.uri = "/api/state", .method = HTTP_GET, .handler = state_get},
        {.uri = "/i2c", .method = HTTP_GET, .handler = i2c_get},
        {.uri = "/camera.jpg", .method = HTTP_GET, .handler = camera_get},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        const esp_err_t err = tr_ota_add_uri(&uris[i]);
        if (err != ESP_OK) {
            return err;
        }
    }
    return ESP_OK;
}
