// 01-ota: the CoreS3 Lite on the home Wi-Fi, with updates over Wi-Fi and
// rollback. This is the base for every CoreS3 Lite app.
//
// All the work is in tr_ota (components/tr_ota): home Wi-Fi,
// http://cores3-lite.local/, POST /update with a token, and rollback.
// No tr_board or tr_web: their status reads chips in StackChan's body, which
// this board does not have. The screen stays off.
#include "esp_err.h"
#include "tr_ota.h"

void app_main(void)
{
    ESP_ERROR_CHECK(tr_ota_start());
}
