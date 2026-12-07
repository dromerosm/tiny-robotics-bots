// 05-ap: the CoreS3 Lite as a Wi-Fi access point for a lab.
//
// One network with the security profile you pick (open, OWE, WPA, WPA2,
// WPA2/WPA3, WPA3-SAE and its variants), to test clients against each mode:
// a laptop, a phone, or another board (StickS3, CoreS3, CoreP4X). The screen
// shows the network, a QR code, the clients and what happens (joins, leaves,
// wrong passwords). Lab clients get DHCP, ping and a read-only page at
// http://192.168.4.1:8080/. The board stays on the home Wi-Fi for updates,
// and a firewall keeps the two networks apart (firewall.c).
#include "ap.h"
#include "events.h"
#include "esp_err.h"
#include "lab.h"
#include "tls.h"
#include "tr_board.h"
#include "tr_ota.h"
#include "ui.h"
#include "web.h"

void app_main(void)
{
    events_init(); // first: before the radio starts, and before any event
    ESP_ERROR_CHECK(tr_ota_add_status(ap_status));
    ESP_ERROR_CHECK(web_start());
    ESP_ERROR_CHECK(tls_web_start());
    ESP_ERROR_CHECK(tr_ota_start());
    // Touch and the power chip (also needed before the screen).
    tr_sensors_init();
    ESP_ERROR_CHECK(ap_start());
    ESP_ERROR_CHECK(lab_start());
    ESP_ERROR_CHECK(tls_start());
    ESP_ERROR_CHECK(ui_start());
}
