// 02-csi: Wi-Fi as a motion sensor. The Atom pings the router about 100 times
// a second and reads the channel state information (CSI) of each answer: how
// the signal arrived on each of 52 subcarriers. A body that moves in the room
// changes the paths the signal takes, so the numbers move too.
//
// csi.c reads and scores the CSI and can stream it over UDP to a computer
// (csi-rx.py). tr_ota does the Wi-Fi, updates and the status on GET /.
#include "csi.h"
#include "esp_err.h"
#include "tr_ota.h"

void app_main(void)
{
    ESP_ERROR_CHECK(csi_start());
    ESP_ERROR_CHECK(tr_ota_start());
}
