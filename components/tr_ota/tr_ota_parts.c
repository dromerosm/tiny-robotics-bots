// tr_ota_parts: see include/tr_ota_parts.h.
#include "esp_attr.h"
#include "tr_ota_parts.h"

#include <string.h>
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_random.h"
#include "esp_task_wdt.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "tr_guard.h"

static const char *TAG = "tr_ota";

esp_err_t tr_ota_nvs_secret(const char *ns, const char *key, char *out, size_t chars)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(ns, NVS_READWRITE, &nvs);
    if (err != ESP_OK) {
        return err;
    }
    size_t len = chars + 1;
    if (nvs_get_str(nvs, key, out, &len) != ESP_OK || len != chars + 1) {
        static const char set[] = "abcdefghijkmnpqrstuvwxyz23456789"; // 32: no bias
        for (size_t i = 0; i < chars; i++) {
            out[i] = set[esp_random() % (sizeof(set) - 1)];
        }
        out[chars] = 0;
        err = nvs_set_str(nvs, key, out);
        if (err == ESP_OK) {
            err = nvs_commit(nvs);
        }
    }
    nvs_close(nvs);
    return err;
}

bool tr_ota_host_is(httpd_req_t *req, const char *name, const char *ip)
{
    char host[72] = "";
    const size_t len = httpd_req_get_hdr_value_len(req, "Host");
    if (len == 0) {
        return true;
    }
    // The server cuts a longer value to fit and still says ESP_OK: refuse it.
    if (len >= sizeof(host) ||
        httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) != ESP_OK) {
        return false;
    }
    const char *ips[] = {ip};
    return tr_guard_host_match(host, name, ips, 1);
}

bool tr_ota_header_is(httpd_req_t *req, const char *header, const char *secret)
{
    // Check the length first: the server cuts a longer value to fit the
    // buffer and still says ESP_OK, so "<secret>x" would pass.
    char given[40] = "";
    const size_t len = httpd_req_get_hdr_value_len(req, header);
    if (len == 0 || len >= sizeof(given) ||
        httpd_req_get_hdr_value_str(req, header, given, sizeof(given)) != ESP_OK) {
        return false;
    }
    return tr_guard_secret_equal(given, len, secret);
}

const char *tr_ota_write_image(httpd_req_t *req, bool unwatch_idle0, const char **status)
{
    *status = "400 Bad Request";
    const esp_partition_t *slot = esp_ota_get_next_update_partition(NULL);
    if (!slot || req->content_len == 0 || req->content_len > slot->size) {
        return "no app image, or it is too large\n";
    }
    esp_ota_handle_t ota;
    // Erase each flash sector just before it is written. Erasing the whole
    // slot at once stalls the CPU for over 1 s.
    if (esp_ota_begin(slot, OTA_WITH_SEQUENTIAL_WRITES, &ota) != ESP_OK) {
        *status = "500 Internal Server Error";
        return "could not start the update\n";
    }
    ESP_LOGI(TAG, "update: receiving %d bytes into %s", (int)req->content_len, slot->label);
    TaskHandle_t idle0 = unwatch_idle0 ? xTaskGetIdleTaskHandleForCore(0) : NULL;
    const bool unwatched = idle0 && esp_task_wdt_delete(idle0) == ESP_OK;
    // One server task, so one update at a time. In PSRAM when the project allows it: esp_ota_write() copies
    // it through internal RAM to the flash.
    static EXT_RAM_BSS_ATTR char buf[4096];
    int left = req->content_len, timeouts = 0;
    const char *problem = NULL;
    while (left > 0 && !problem) {
        const int n = httpd_req_recv(req, buf, left < (int)sizeof(buf) ? left : (int)sizeof(buf));
        if (n == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 3) {
            continue;
        }
        if (n <= 0) {
            problem = "the upload stopped\n";
        } else if (esp_ota_write(ota, buf, n) != ESP_OK) {
            problem = "could not write the flash\n";
        } else {
            timeouts = 0;
            left -= n;
        }
    }
    if (problem) {
        esp_ota_abort(ota);
        // esp_ota_end() checks the image (chip, size, checksum) before we boot from it.
    } else if (esp_ota_end(ota) != ESP_OK || esp_ota_set_boot_partition(slot) != ESP_OK) {
        problem = "bad image\n";
    }
    if (unwatched) {
        esp_task_wdt_add(idle0);
    }
    if (problem) {
        ESP_LOGW(TAG, "update: failed, %.*s", (int)strcspn(problem, "\n"), problem);
    }
    return problem;
}

// The robot icon of robotics.diegoromero.es (an SVG, 0.5 KB). Browsers ask
// for it anyway; a 404 would fill the log with warnings.
extern const char favicon_start[] asm("_binary_favicon_svg_start");
extern const char favicon_end[] asm("_binary_favicon_svg_end");

esp_err_t tr_ota_favicon(httpd_req_t *req)
{
    httpd_resp_set_type(req, "image/svg+xml");
    httpd_resp_set_hdr(req, "Cache-Control", "max-age=86400");
    return httpd_resp_send(req, favicon_start, favicon_end - favicon_start - 1); // no final 0
}
