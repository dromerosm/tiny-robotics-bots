// 01-ota: the StickS3 on the home Wi-Fi, with updates over Wi-Fi and rollback.
//
// All the work is in the tr_ota component (components/tr_ota): home Wi-Fi,
// http://sticks3.local/, POST /update with a token, and rollback. Every app
// for the stick calls tr_ota_start() the same way, so it can always take the
// next update. The token is printed on the USB port at boot.
#include "esp_err.h"
#include "tr_ota.h"

void app_main(void)
{
    ESP_ERROR_CHECK(tr_ota_start());
}
