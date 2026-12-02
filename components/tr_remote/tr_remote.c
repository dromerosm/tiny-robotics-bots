// tr_remote: the pairing of a remote and a robot over ESP-NOW (see
// tr_remote.h). The keys and the addresses come from Kconfig, set at build
// time from environment variables.
#include "tr_remote.h"
#include <stdio.h>
#include <string.h>
#include "esp_check.h"
#include "esp_now.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/timers.h"
#include "nvs.h"
#include "replay.h"
#include "sdkconfig.h"

static const char *TAG = "tr_remote";
static uint8_t peer_mac[6];
static bool paired;

// The epoch is kept in NVS, so a reboot never makes it go back: "tx" on the
// stick (the epoch it sends), "rx" on the robot (the newest it took).
#define NVS_SPACE "tr_remote"
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static tr_replay_t rx;                     // robot
static uint32_t tx_epoch, saved_rx_epoch;  // stick; robot
static uint16_t tx_seq;
static bool tx_wrapped;

static uint32_t load_epoch(const char *key)
{
    nvs_handle_t nvs;
    uint32_t value = 0;
    if (nvs_open(NVS_SPACE, NVS_READONLY, &nvs) == ESP_OK) {
        nvs_get_u32(nvs, key, &value);
        nvs_close(nvs);
    }
    return value;
}

static void save_epoch(const char *key, uint32_t value)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_SPACE, NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        err = nvs_set_u32(nvs, key, value);
        if (err == ESP_OK) {
            err = nvs_commit(nvs);
        }
        nvs_close(nvs);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "could not save the epoch (%s)", esp_err_to_name(err));
    }
}

// On the robot, in the timer task: the receive callback runs in the Wi-Fi
// task, which must not wait for a flash write.
static void save_rx_epoch(void *arg, uint32_t epoch)
{
    if (epoch > saved_rx_epoch) {
        saved_rx_epoch = epoch;
        save_epoch("rx", epoch);
    }
}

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
    // The replay check (needs nvs_flash_init() first; without NVS it still
    // works, but a reboot forgets the epoch).
    if (robot) {
        saved_rx_epoch = load_epoch("rx");
        tr_replay_init(&rx, saved_rx_epoch);
    } else {
        tx_epoch = load_epoch("tx") + 1;
        save_epoch("tx", tx_epoch);
        tx_seq = 0;
    }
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

void tr_remote_stamp(tr_remote_msg_t *m)
{
    // Not paired: no epoch file is used, but the message is still stamped.
    if (tx_epoch == 0) {
        tx_epoch = 1;
    }
    if (tx_wrapped) {
        // seq went round: a new epoch, so (epoch, seq) keeps growing.
        tx_wrapped = false;
        tx_epoch++;
        if (paired) {
            save_epoch("tx", tx_epoch);
        }
    }
    m->magic = TR_REMOTE_MAGIC;
    m->version = TR_REMOTE_VERSION;
    m->epoch = tx_epoch;
    m->seq = tx_seq++;
    tx_wrapped = tx_seq == 0;
}

bool tr_remote_fresh(const tr_remote_msg_t *m)
{
    if (!paired) {
        return true; // anyone may send anyway
    }
    portENTER_CRITICAL(&lock);
    const tr_replay_result_t r = tr_replay_check(&rx, m->epoch, m->seq);
    portEXIT_CRITICAL(&lock);
    if (r == TR_REPLAY_NEW_EPOCH &&
        xTimerPendFunctionCall(save_rx_epoch, NULL, m->epoch, 0) != pdPASS) {
        ESP_LOGW(TAG, "epoch %lu not saved: timer queue full", (unsigned long)m->epoch);
    }
    return r != TR_REPLAY_DROP;
}
