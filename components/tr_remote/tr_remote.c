// tr_remote: the pairing of a remote and a robot over ESP-NOW (see
// tr_remote.h). The keys and the addresses come from Kconfig, set at build
// time from environment variables.
#include "tr_remote.h"
#include <stdio.h>
#include <string.h>
#include "esp_check.h"
#include "esp_now.h"
#include "esp_wifi.h"
#include "sdkconfig.h"

static const char *TAG = "tr_remote";
static uint8_t peer_mac[6];
static bool paired;

static bool hex16(const char *s, uint8_t out[16])
{
    if (strlen(s) != 32) {
        return false;
    }
    for (int i = 0; i < 16; i++) {
        unsigned v;
        if (sscanf(s + 2 * i, "%2x", &v) != 1) {
            return false;
        }
        out[i] = (uint8_t)v;
    }
    return true;
}

static bool mac(const char *s, uint8_t out[6])
{
    unsigned m[6];
    if (strlen(s) != 17 ||
        sscanf(s, "%2x:%2x:%2x:%2x:%2x:%2x", &m[0], &m[1], &m[2], &m[3], &m[4], &m[5]) != 6) {
        return false;
    }
    for (int i = 0; i < 6; i++) {
        out[i] = (uint8_t)m[i];
    }
    return true;
}

bool tr_remote_paired(void)
{
    return CONFIG_TR_REMOTE_PMK[0] && CONFIG_TR_REMOTE_LMK[0] && CONFIG_TR_REMOTE_ROBOT_MAC[0] &&
           CONFIG_TR_REMOTE_STICK_MAC[0];
}

esp_err_t tr_remote_setup(bool robot, uint8_t peer[6])
{
    memset(peer, 0, 6);
    esp_now_peer_info_t p = {.channel = 0, .ifidx = WIFI_IF_STA}; // channel 0: the Wi-Fi's
    if (!tr_remote_paired()) {
        ESP_LOGW(TAG, "not paired: no encryption, %s",
                 robot ? "any remote is taken" : "sent to everyone");
        if (robot) {
            return ESP_OK;
        }
        memset(p.peer_addr, 0xff, 6);
        memcpy(peer, p.peer_addr, 6);
        return esp_now_add_peer(&p);
    }
    uint8_t pmk[16];
    ESP_RETURN_ON_FALSE(hex16(CONFIG_TR_REMOTE_PMK, pmk) && hex16(CONFIG_TR_REMOTE_LMK, p.lmk),
                        ESP_ERR_INVALID_ARG, TAG, "keys must be 32 hex digits");
    ESP_RETURN_ON_FALSE(
        mac(robot ? CONFIG_TR_REMOTE_STICK_MAC : CONFIG_TR_REMOTE_ROBOT_MAC, p.peer_addr),
        ESP_ERR_INVALID_ARG, TAG, "MAC address must be aa:bb:cc:dd:ee:ff");
    ESP_RETURN_ON_ERROR(esp_now_set_pmk(pmk), TAG, "primary key");
    p.encrypt = true;
    ESP_RETURN_ON_ERROR(esp_now_add_peer(&p), TAG, "peer");
    memcpy(peer_mac, p.peer_addr, 6);
    memcpy(peer, p.peer_addr, 6);
    paired = true;
    ESP_LOGI(TAG, "paired with %02x:%02x:%02x:%02x:%02x:%02x, encrypted", peer[0], peer[1], peer[2],
             peer[3], peer[4], peer[5]);
    return ESP_OK;
}

bool tr_remote_from_peer(const uint8_t src[6])
{
    if (!tr_remote_paired()) {
        return true;
    }
    return paired && memcmp(src, peer_mac, 6) == 0; // set up, and from the stick
}
