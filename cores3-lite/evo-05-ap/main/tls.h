// tls: HTTPS (443) and mutual TLS (8443) for the lab. See tls.c.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

// Start the HTTPS servers, if NVS holds a certificate and a key. Call after
// ap_start(). tls_web_start() adds GET and POST /tls to tr_ota's server.
esp_err_t tls_start(void);
esp_err_t tls_web_start(void);

// The name (CN) in the client certificate of a mutual TLS connection.
bool tls_client_name(int fd, char *out, size_t size);

// The number of the TLS connection on this socket (as in GET /ap/events),
// 0 if there is none.
uint32_t tls_conn(int fd);

// A copy of the lab CA's PEM text with its final 0. False if there is none.
bool tls_ca_copy(char *out, size_t size);
