// lab: the read-only web page for lab clients. See lab.c.
#pragma once

#include "esp_err.h"

// Start the server on LAB_PORT. Call after ap_start().
esp_err_t lab_start(void);
