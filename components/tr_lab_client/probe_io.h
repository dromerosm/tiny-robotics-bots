#pragma once
#include "lab.h"
#include "esp_http_server.h"
#include "esp_http_client.h"

const char *lab_ap_host(void);
void lab_set_note(const char *note);
bool lab_wait_home(void);
bool lab_set_profile(const char *profile);
bool lab_read_profile(char *key, size_t size);
int lab_http(esp_http_client_method_t method, const char *url, bool token, char *body, size_t size);
typedef struct {
    char resource[24]; // X-Lab-Resource: what served the answer ("" for none)
    char event[24];    // X-Lab-Event: <boot>-<n> of its own event
} lab_http_id_t;
int lab_http_id(esp_http_client_method_t method, const char *url, bool token, char *body,
                size_t size, lab_http_id_t *id);
void probe_join(lab_result_t *r, const lab_neg_case_t *negative, void (*connected)(void));
#if LAB_TLS
void lab_tls_request(const lab_tls_case_t *c, lab_tls_result_t *r);
#endif

void probe_run(void);
esp_err_t probe_page(httpd_req_t *req);
int probe_status(int index, char *out, size_t size);
void probe_recover(void);
