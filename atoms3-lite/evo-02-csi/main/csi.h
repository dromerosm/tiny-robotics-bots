// CSI from the router's answers: a motion score on the Atom, and the raw
// numbers over UDP for a computer.
#pragma once

#include "esp_err.h"

// Adds the status line and the endpoints, and starts a task that waits for
// Wi-Fi, then turns CSI on and pings the router. Call before tr_ota_start().
esp_err_t csi_start(void);
