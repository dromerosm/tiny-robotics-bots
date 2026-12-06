// lab: the read-only web pages for lab clients. See lab.c.
#pragma once

#include "esp_err.h"
#include "esp_http_server.h"

typedef enum { LAB_HTTP, LAB_TLS, LAB_MUTUAL_TLS } lab_transport_t;

// Start the plain HTTP server on LAB_PORT. Call after ap_start().
esp_err_t lab_start(void);
// Add the lab pages to a server (tls.c uses it for its HTTPS servers).
void lab_register(httpd_handle_t server, lab_transport_t mode);
