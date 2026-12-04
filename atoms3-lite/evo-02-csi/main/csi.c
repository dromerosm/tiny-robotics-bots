// CSI from the router's answers.
//
// The Wi-Fi chip gives the CSI of each frame it receives: for each subcarrier,
// a complex number (imaginary and real part, int8 each) that says how strong
// the signal arrived and with what phase. We keep only the legacy long
// training field (LLTF): 64 subcarriers, in every kind of frame. 52 of them
// carry signal (1..26 and 38..63, that is -26..-1); the others are the DC and
// the guard bands.
//
// To get frames at a steady rate, a ping session asks the router 100 times a
// second, and we keep only frames whose sender is the router.
//
// The motion score: each frame's amplitudes are divided by their mean, so a
// change of the chip's gain (it scales the CSI by itself) does not count.
// Then, per subcarrier, the standard deviation over the last second, and the
// mean of those over the subcarriers, times 1000. A still room gives a low
// and steady number; a person walking makes it jump.
//
// The Wi-Fi task calls the CSI callback, so the callback only copies the frame
// to a queue. A task of ours does the rest.
#include "csi.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_check.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "ping/ping_sock.h"
#include "tr_ota.h"

static const char *TAG = "csi";

#define PING_MS 10  // 100 pings a second
#define WIN     100 // frames in the motion window, about 1 s
#define SC      64  // LLTF subcarriers
#define CSI_LEN (SC * 2)
#define QUEUE   32

typedef struct {
    uint32_t time_us; // the chip's receive time
    int8_t rssi;
    uint8_t channel;
    int8_t buf[CSI_LEN]; // pairs of imaginary, real
} frame_t;

// The UDP packet: "CSI1", a sequence number, then the frame as above.
typedef struct __attribute__((packed)) {
    char magic[4];
    uint32_t seq;
    uint32_t time_us;
    int8_t rssi;
    uint8_t channel;
    int8_t buf[CSI_LEN];
} packet_t;

static QueueHandle_t queue;
static uint8_t ap_mac[6];
static volatile uint32_t dropped;

// The last second, for GET / and /api/csi. Written by our task only.
static volatile float motion;
static volatile int rate_hz, rssi_now;
static volatile uint32_t frames;

// The UDP destination, set by POST /csi/udp. port 0 = off.
static volatile uint32_t udp_ip; // network order
static volatile uint16_t udp_port;

static bool used(int k)
{
    return (k >= 1 && k <= 26) || (k >= 38 && k <= 63);
}

static void on_csi(void *ctx, wifi_csi_info_t *info)
{
    if (info->len < CSI_LEN || memcmp(info->mac, ap_mac, 6) != 0) {
        return;
    }
    frame_t f = {
        .time_us = info->rx_ctrl.timestamp,
        .rssi = info->rx_ctrl.rssi,
        .channel = info->rx_ctrl.channel,
    };
    // The first 4 bytes may be invalid (a hardware limit): then leave them 0.
    int skip = info->first_word_invalid ? 4 : 0;
    memcpy(f.buf + skip, info->buf + skip, CSI_LEN - skip);
    if (xQueueSend(queue, &f, 0) != pdTRUE) {
        dropped++;
    }
}

static void send_udp(int *sock, const frame_t *f, uint32_t seq)
{
    uint16_t port = udp_port;
    if (port == 0) {
        return;
    }
    if (*sock < 0) {
        *sock = socket(AF_INET, SOCK_DGRAM, 0);
        if (*sock < 0) {
            return;
        }
    }
    packet_t p = {.magic = {'C', 'S', 'I', '1'},
                  .seq = seq,
                  .time_us = f->time_us,
                  .rssi = f->rssi,
                  .channel = f->channel};
    memcpy(p.buf, f->buf, CSI_LEN);
    struct sockaddr_in to = {
        .sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = udp_ip};
    sendto(*sock, &p, sizeof(p), 0, (struct sockaddr *)&to, sizeof(to));
}

// Wait for an IPv4 address, then turn CSI on and ping the router.
static esp_err_t start_radio(void)
{
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t ip = {0};
    while (sta == NULL || esp_netif_get_ip_info(sta, &ip) != ESP_OK || ip.gw.addr == 0) {
        vTaskDelay(pdMS_TO_TICKS(500));
        sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    }
    wifi_ap_record_t ap;
    ESP_RETURN_ON_ERROR(esp_wifi_sta_get_ap_info(&ap), TAG, "ap info");
    memcpy(ap_mac, ap.bssid, 6);

    // Power save makes the chip skip frames, so the rate would be uneven.
    ESP_RETURN_ON_ERROR(esp_wifi_set_ps(WIFI_PS_NONE), TAG, "ps");
    wifi_csi_config_t cfg = {
        .lltf_en = true,
        .htltf_en = false,
        .stbc_htltf2_en = false,
        .ltf_merge_en = false,
        .channel_filter_en = false, // keep the subcarriers independent
        .manu_scale = false,
    };
    ESP_RETURN_ON_ERROR(esp_wifi_set_csi_config(&cfg), TAG, "csi config");
    ESP_RETURN_ON_ERROR(esp_wifi_set_csi_rx_cb(on_csi, NULL), TAG, "csi cb");
    ESP_RETURN_ON_ERROR(esp_wifi_set_csi(true), TAG, "csi on");

    esp_ping_config_t pc = ESP_PING_DEFAULT_CONFIG();
    pc.target_addr.type = IPADDR_TYPE_V4;
    pc.target_addr.u_addr.ip4.addr = ip.gw.addr;
    pc.count = ESP_PING_COUNT_INFINITE;
    pc.interval_ms = PING_MS;
    pc.timeout_ms = 100;
    pc.data_size = 8;
    esp_ping_callbacks_t cbs = {0};
    esp_ping_handle_t ping;
    ESP_RETURN_ON_ERROR(esp_ping_new_session(&pc, &cbs, &ping), TAG, "ping");
    ESP_RETURN_ON_ERROR(esp_ping_start(ping), TAG, "ping start");
    ESP_LOGI(TAG, "on: pinging " IPSTR " every %d ms, channel %d", IP2STR(&ip.gw), PING_MS,
             ap.primary);
    return ESP_OK;
}

static void csi_task(void *arg)
{
    if (start_radio() != ESP_OK) {
        ESP_LOGE(TAG, "could not start");
        vTaskDelete(NULL);
    }
    static float amp[WIN][SC]; // normalized amplitudes, a ring
    static float sum[SC], sumsq[SC];
    int head = 0, filled = 0, count = 0, sock = -1;
    uint32_t seq = 0;
    int64_t second = esp_timer_get_time();
    frame_t f;

    for (;;) {
        if (xQueueReceive(queue, &f, pdMS_TO_TICKS(1000)) == pdTRUE) {
            send_udp(&sock, &f, seq++);

            float a[SC], mean = 0;
            int n = 0;
            for (int k = 0; k < SC; k++) {
                float im = f.buf[2 * k], re = f.buf[2 * k + 1];
                a[k] = sqrtf(im * im + re * re);
                if (used(k)) {
                    mean += a[k];
                    n++;
                }
            }
            mean = mean > 0 ? mean / n : 1;
            for (int k = 0; k < SC; k++) {
                float v = a[k] / mean;
                if (filled == WIN) {
                    float old = amp[head][k];
                    sum[k] -= old;
                    sumsq[k] -= old * old;
                }
                amp[head][k] = v;
                sum[k] += v;
                sumsq[k] += v * v;
            }
            head = (head + 1) % WIN;
            if (filled < WIN) {
                filled++;
            }
            count++;
            frames++;
            rssi_now = f.rssi;
        }

        int64_t now = esp_timer_get_time();
        if (now - second >= 1000000) {
            float score = 0;
            if (filled > 1) {
                int n = 0;
                for (int k = 0; k < SC; k++) {
                    if (!used(k)) {
                        continue;
                    }
                    float m = sum[k] / filled;
                    float var = sumsq[k] / filled - m * m;
                    score += var > 0 ? sqrtf(var) : 0;
                    n++;
                }
                score = score / n * 1000;
            }
            motion = score;
            rate_hz = count;
            count = 0;
            second = now;
        }
    }
}

static void csi_status(char *text, size_t size)
{
    snprintf(text, size, "csi: %d Hz, motion %.0f, rssi %d, frames %lu, dropped %lu, udp %s\n",
             rate_hz, motion, rssi_now, (unsigned long)frames, (unsigned long)dropped,
             udp_port ? "on" : "off");
}

static esp_err_t get_csi(httpd_req_t *req)
{
    char json[160];
    snprintf(
        json, sizeof(json),
        "{\"hz\":%d,\"motion\":%.1f,\"rssi\":%d,\"frames\":%lu,\"dropped\":%lu,\"udp_port\":%u}\n",
        rate_hz, motion, rssi_now, (unsigned long)frames, (unsigned long)dropped, udp_port);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, json);
}

// POST /csi/udp?port=N streams every frame to the computer that asks, on UDP
// port N. Only to that computer: the request's own IPv4 address. port=0 stops.
static esp_err_t post_udp(httpd_req_t *req)
{
    if (!tr_ota_token_ok(req)) {
        return ESP_OK;
    }
    char query[32], val[8];
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
        httpd_query_key_value(query, "port", val, sizeof(val)) != ESP_OK) {
        tr_ota_send_error(req, "400 Bad Request", "use ?port=N (0 stops)\n");
        return ESP_OK;
    }
    int port = atoi(val);
    if (port < 0 || port > 65535) {
        tr_ota_send_error(req, "400 Bad Request", "bad port\n");
        return ESP_OK;
    }
    if (port == 0) {
        udp_port = 0;
        return httpd_resp_sendstr(req, "udp off\n");
    }

    struct sockaddr_storage peer;
    socklen_t len = sizeof(peer);
    if (getpeername(httpd_req_to_sockfd(req), (struct sockaddr *)&peer, &len) != 0) {
        tr_ota_send_error(req, "500 Internal Server Error", "no peer\n");
        return ESP_OK;
    }
    uint32_t ip = 0;
    if (peer.ss_family == AF_INET) {
        ip = ((struct sockaddr_in *)&peer)->sin_addr.s_addr;
    } else if (peer.ss_family == AF_INET6) {
        const uint8_t *b = ((struct sockaddr_in6 *)&peer)->sin6_addr.s6_addr;
        static const uint8_t mapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
        if (memcmp(b, mapped, 12) == 0) {
            memcpy(&ip, b + 12, 4);
        }
    }
    if (ip == 0) {
        tr_ota_send_error(req, "400 Bad Request",
                          "ask over IPv4 (use the Atom's IP, not atom2.local)\n");
        return ESP_OK;
    }
    udp_ip = ip;
    udp_port = port;
    char text[48];
    snprintf(text, sizeof(text), "udp on: " IPSTR ":%d\n", IP2STR((esp_ip4_addr_t *)&ip), port);
    ESP_LOGI(TAG, "%s", text);
    return httpd_resp_sendstr(req, text);
}

esp_err_t csi_start(void)
{
    queue = xQueueCreate(QUEUE, sizeof(frame_t));
    ESP_RETURN_ON_FALSE(queue, ESP_ERR_NO_MEM, TAG, "queue");
    ESP_RETURN_ON_ERROR(tr_ota_add_status(csi_status), TAG, "status");
    static const httpd_uri_t get = {.uri = "/api/csi", .method = HTTP_GET, .handler = get_csi};
    static const httpd_uri_t udp = {.uri = "/csi/udp", .method = HTTP_POST, .handler = post_udp};
    ESP_RETURN_ON_ERROR(tr_ota_add_uri(&get), TAG, "uri");
    ESP_RETURN_ON_ERROR(tr_ota_add_uri(&udp), TAG, "uri");
    BaseType_t ok = xTaskCreate(csi_task, "csi", 4096, NULL, 5, NULL);
    return ok == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}
