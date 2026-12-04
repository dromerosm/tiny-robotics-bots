// 01-ota: the second AtomS3 Lite on the home Wi-Fi, with updates over Wi-Fi
// and rollback. Nothing else: it is the base for the next evos.
//
// tr_ota (components/tr_ota) does the Wi-Fi, http://atom2.local/, the status
// on GET /, POST /update with a token, and rollback. The token is printed on
// the USB port at boot.
#include "esp_err.h"
#include "tr_ota.h"

void app_main(void)
{
    ESP_ERROR_CHECK(tr_ota_start());
}
