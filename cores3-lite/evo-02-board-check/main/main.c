// 02-check: every part of the CoreS3 Lite, with the shared StackChan code.
//
// tr_board was written for the CoreS3 in StackChan's head, and the Lite has
// the same chips on the same pins, so this app uses it as it is. It does not
// use tr_web: that page is StackChan's (head, servos, side LEDs). web.c is the
// Lite's own page, with only the parts it has. The ToF4M on port A needs the port's 5 V.
#include "esp_err.h"
#include "esp_log.h"
#include "tr_board.h"
#include "tr_ota.h"
#include "web.h"
#include "parts.h"
#include "power.h"
#include "test.h"

void app_main(void)
{
    ESP_ERROR_CHECK(tr_ota_add_status(tr_board_status));
    ESP_ERROR_CHECK(tr_ota_start());
    tr_sensors_init();
    ESP_ERROR_CHECK(web_start());
    ESP_ERROR_CHECK(test_start());
    ESP_ERROR_CHECK(parts_start());
    ESP_ERROR_CHECK(power_start());
    if (tr_port_power(true) != ESP_OK) {
        ESP_LOGW("check", "no 5 V on port A");
    }
}
