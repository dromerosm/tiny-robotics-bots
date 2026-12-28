// status: see status.h.
#include "status.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "tr_board.h"

// Spain: CET, CEST in summer.
#define TZ "CET-1CEST,M3.5.0,M10.5.0/3"

static int bcd(uint8_t v)
{
    return (v >> 4) * 10 + (v & 0x0F);
}

void status_init(void)
{
    setenv("TZ", "UTC0", 1);
    tzset();
    uint8_t b[7];
    bool read = true;
    for (int i = 0; i < 7 && read; i++) {
        read = tr_board_reg_read(0x51, (uint8_t)(0x02 + i), &b[i]) == ESP_OK;
    }
    // A clock that cannot be read: the time comes from the network later,
    // and the timezone below still has to be set.
    if (read && !(b[0] & 0x80)) { // bit 7: the clock lost power
        struct tm t = {
            .tm_sec = bcd(b[0] & 0x7F),
            .tm_min = bcd(b[1] & 0x7F),
            .tm_hour = bcd(b[2] & 0x3F),
            .tm_mday = bcd(b[3] & 0x3F),
            .tm_mon = bcd(b[5] & 0x1F) - 1,
            .tm_year = bcd(b[6]) + (b[5] & 0x80 ? 0 : 100),
        };
        const struct timeval tv = {.tv_sec = mktime(&t)}; // mktime in UTC
        settimeofday(&tv, NULL);
    }
    setenv("TZ", TZ, 1);
    tzset();
}

void status_get(status_t *s, bool full)
{
    memset(s, 0, sizeof(*s));
    tr_power_t p;
    if (tr_power_read(&p) == ESP_OK) {
        s->battery = p.battery;
        s->percent = p.percent;
        s->mv = p.millivolts;
        s->usb = p.usb;
        s->usb_mv = p.usb_mv;
        s->charge = p.state;
    }
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        s->online = true;
        strlcpy(s->ssid, (const char *)ap.ssid, sizeof(s->ssid));
        s->rssi = ap.rssi;
        esp_netif_ip_info_t info;
        esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
        if (sta && esp_netif_get_ip_info(sta, &info) == ESP_OK) {
            snprintf(s->ip, sizeof(s->ip), IPSTR, IP2STR(&info.ip));
        }
    }
    s->uptime_s = (long)(esp_timer_get_time() / 1000000);
    s->chip_c = NAN;
    if (full) { // the chip temperature, from tr_board's status lines
        static char text[1024];
        tr_sensors_status(text, sizeof(text));
        const char *t = strstr(text, "ESP32-S3: ");
        s->chip_c = t ? strtof(t + 10, NULL) : NAN;
    }
    const time_t now = time(NULL);
    s->clock_set = now > 1700000000; // after 2023: set from the BM8563
    struct tm lt;
    localtime_r(&now, &lt);
    strftime(s->time, sizeof(s->time), "%H:%M", &lt);
}

void status_line(char *text, size_t size)
{
    status_t s;
    status_get(&s, false);
    char wifi[16] = "no Wi-Fi", bat[8] = "";
    if (s.online) {
        snprintf(wifi, sizeof(wifi), "%d dBm", s.rssi);
    }
    if (s.battery) {
        snprintf(bat, sizeof(bat), "%d%%", s.percent);
    }
    snprintf(text, size, "%s   %s   %s", s.clock_set ? s.time : "--:--", wifi, bat);
}

static uint8_t to_bcd(int v)
{
    return (uint8_t)((v / 10) << 4 | v % 10);
}

// SNTP set the system clock: copy it into the BM8563 (it keeps UTC).
static void on_sync(struct timeval *tv)
{
    struct tm t;
    gmtime_r(&tv->tv_sec, &t);
    const uint8_t v[7] = {to_bcd(t.tm_sec),       to_bcd(t.tm_min),   to_bcd(t.tm_hour),
                          to_bcd(t.tm_mday),      (uint8_t)t.tm_wday, to_bcd(t.tm_mon + 1),
                          to_bcd(t.tm_year % 100)};
    for (int i = 0; i < 7; i++) {
        tr_board_reg_write(0x51, (uint8_t)(0x02 + i), v[i]);
    }
    ESP_LOGI("status", "clock set from the network, and the BM8563 with it");
}

void status_sntp_start(void)
{
    esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    cfg.sync_cb = on_sync;
    esp_netif_sntp_init(&cfg);
}
