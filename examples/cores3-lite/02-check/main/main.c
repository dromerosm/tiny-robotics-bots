// 02-check: every part of the CoreS3 Lite, with the shared StackChan code.
//
// tr_board was written for the CoreS3 in StackChan's head, and the Lite has
// the same chips on the same pins. This app starts tr_board and tr_web as the
// StackChan examples do, so we can see on the board which parts work as they
// are. The ToF4M on port A needs the port's 5 V.
#include "esp_err.h"
#include "esp_log.h"
#include "tr_board.h"
#include "tr_ota.h"
#include "tr_web.h"
#include "parts.h"
#include "test.h"

void app_main(void)
{
    ESP_ERROR_CHECK(tr_ota_add_status(tr_board_status));
    ESP_ERROR_CHECK(tr_ota_start());
    ESP_ERROR_CHECK(tr_web_start());
    ESP_ERROR_CHECK(test_start());
    ESP_ERROR_CHECK(parts_start());
    if (tr_port_power(true) != ESP_OK) {
        ESP_LOGW("check", "no 5 V on port A");
    }
}
