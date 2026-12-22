// photos: the Photocall photos in their own flash partition ("photos", 1 MB),
// and the last photo booth picture.
//
// Five slots of 0x26000 bytes. Each one is a 16-byte header and a 320 x 240
// RGB565 picture in the screen's byte order (high byte first), made on the
// Mac by photos.sh. The partition is mapped into memory, so a photo goes to
// the screen straight from flash, with no copy.
//
//   GET  /photos               the slots, one line each
//   POST /photos?n=0           (token) the 153600 bytes of photo n as the body
//   POST /photos?n=0&delete=1  (token) empty slot n
//   GET  /photo.jpg (token)    the last photo booth picture, as a JPEG
#include "photos.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_flash.h"
#include "esp_partition.h"
#include "img_converters.h"
#include "tr_ota.h"
#include <stdarg.h>

// Appends to b (size bytes, n used). n never passes size - 1, so the next append stays inside b
// and b stays a string: what does not fit is cut.
__attribute__((format(printf, 4, 5))) static size_t addf(char *b, size_t n, size_t size,
                                                         const char *f, ...)
{
    if (n >= size)
        return size ? size - 1 : 0;
    va_list a;
    va_start(a, f);
    const int r = vsnprintf(b + n, size - n, f, a);
    va_end(a);
    if (r < 0)
        return n;
    return (size_t)r < size - n ? n + (size_t)r : size - 1;
}

static const char *TAG = "photos";
#define SLOT 0x26000
// Where partitions.csv puts it: just after ota_1.
#define PHOTOS_OFFSET 0xa00000
#define PHOTOS_SIZE   0x100000
#define MAGIC         0x31544850 // "PHT1"

typedef struct {
    uint32_t magic;
    uint16_t w, h;
    uint32_t len;
    uint32_t reserved;
} header_t;

static const esp_partition_t *part;
static const uint8_t *map; // the whole partition, read-only
static esp_partition_mmap_handle_t map_handle;
static uint16_t *shot; // the last booth picture, in PSRAM
static volatile bool have_shot;

const uint16_t *photos_get(int n)
{
    if (!map || n < 0 || n >= PHOTOS_MAX) {
        return NULL;
    }
    const header_t *h = (const header_t *)(map + n * SLOT);
    if (h->magic != MAGIC || h->w != PHOTO_W || h->h != PHOTO_H) {
        return NULL;
    }
    return (const uint16_t *)(map + n * SLOT + sizeof(header_t));
}

int photos_count(void)
{
    int n = 0;
    for (int i = 0; i < PHOTOS_MAX; i++) {
        n += photos_get(i) != NULL;
    }
    return n;
}

int photos_next(int from, int dir)
{
    for (int k = 1; k <= PHOTOS_MAX; k++) {
        const int i = ((from + dir * k) % PHOTOS_MAX + PHOTOS_MAX) % PHOTOS_MAX;
        if (photos_get(i)) {
            return i;
        }
    }
    return -1;
}

uint16_t *photos_shot_buffer(void)
{
    return shot;
}

void photos_shot_done(void)
{
    have_shot = true;
}

static esp_err_t list_get(httpd_req_t *req)
{
    char text[200];
    int at = 0;
    for (int i = 0; i < PHOTOS_MAX; i++) {
        at = addf(text, at, sizeof(text), "photo %d: %s\n", i, photos_get(i) ? "yes" : "empty");
    }
    at = addf(text, at, sizeof(text), "booth picture: %s\n", have_shot ? "/photo.jpg" : "none yet");
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_send(req, text, at);
}

static esp_err_t upload_post(httpd_req_t *req)
{
    if (!tr_ota_token_ok(req)) {
        return ESP_OK;
    }
    char q[32], v[8];
    int n = -1;
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK &&
        httpd_query_key_value(q, "n", v, sizeof(v)) == ESP_OK) {
        n = atoi(v);
    }
    if (!part || n < 0 || n >= PHOTOS_MAX) {
        tr_ota_send_error(req, "400 Bad Request", "n=0 to 4\n");
        return ESP_OK;
    }
    const bool del = httpd_query_key_value(q, "delete", v, sizeof(v)) == ESP_OK;
    if (!del && req->content_len != PHOTO_BYTES) {
        tr_ota_send_error(req, "400 Bad Request",
                          "the body must be 153600 bytes (320 x 240 RGB565)\n");
        return ESP_OK;
    }
    const uint32_t base = (uint32_t)n * SLOT;
    esp_err_t err = esp_partition_erase_range(part, base, SLOT);
    // The pixels first, the header last: a cut upload leaves no valid photo.
    static uint8_t buf[4096];
    for (size_t done = 0; !del && err == ESP_OK && done < PHOTO_BYTES;) {
        const int r = httpd_req_recv(req, (char *)buf, sizeof(buf));
        if (r <= 0) {
            err = ESP_FAIL;
            break;
        }
        err = esp_partition_write(part, base + sizeof(header_t) + done, buf, r);
        done += r;
    }
    if (!del && err == ESP_OK) {
        const header_t h = {.magic = MAGIC, .w = PHOTO_W, .h = PHOTO_H, .len = PHOTO_BYTES};
        err = esp_partition_write(part, base, &h, sizeof(h));
    }
    if (err != ESP_OK) {
        tr_ota_send_error(req, "500 Internal Server Error", esp_err_to_name(err));
        return ESP_OK;
    }
    ESP_LOGI(TAG, "photo %d %s", n, del ? "deleted" : "saved");
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, del ? "deleted\n" : "saved\n");
}

static esp_err_t shot_get(httpd_req_t *req)
{
    if (!tr_ota_token_ok(req)) {
        return ESP_OK; // it has sent the 403 answer
    }
    if (!have_shot) {
        tr_ota_send_error(req, "404 Not Found", "no booth picture yet\n");
        return ESP_OK;
    }
    uint8_t *jpg = NULL;
    size_t len = 0;
    if (!fmt2jpg((uint8_t *)shot, PHOTO_BYTES, PHOTO_W, PHOTO_H, PIXFORMAT_RGB565, 85, &jpg,
                 &len)) {
        tr_ota_send_error(req, "500 Internal Server Error", "JPEG failed\n");
        return ESP_OK;
    }
    httpd_resp_set_type(req, "image/jpeg");
    httpd_resp_set_hdr(req, "Content-Disposition", "inline; filename=\"photocall.jpg\"");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    const esp_err_t err = httpd_resp_send(req, (const char *)jpg, len);
    free(jpg);
    return err;
}

esp_err_t photos_start(void)
{
    shot = heap_caps_malloc(PHOTO_BYTES, MALLOC_CAP_SPIRAM);
    part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x40, "photos");
    if (!part) {
        // A board flashed with tr_ota's table (01-ota, 02-check, then this app
        // over Wi-Fi) has no photos partition, but the flash after ota_1 is
        // free. Declare the same partition there, so no USB flash is needed.
        const esp_err_t err =
            esp_partition_register_external(esp_flash_default_chip, PHOTOS_OFFSET, PHOTOS_SIZE,
                                            "photos", ESP_PARTITION_TYPE_DATA, 0x40, &part);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "no photos partition: %s", esp_err_to_name(err));
            part = NULL;
        }
    }
    if (!part) {
        map = NULL;
    } else if (esp_partition_mmap(part, 0, part->size, ESP_PARTITION_MMAP_DATA, (const void **)&map,
                                  &map_handle) != ESP_OK) {
        ESP_LOGW(TAG, "could not map the photos partition");
        map = NULL;
    } else {
        ESP_LOGI(TAG, "%d photos", photos_count());
    }
    static const httpd_uri_t uris[] = {
        {.uri = "/photos", .method = HTTP_GET, .handler = list_get},
        {.uri = "/photos", .method = HTTP_POST, .handler = upload_post},
        {.uri = "/photo.jpg", .method = HTTP_GET, .handler = shot_get},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        ESP_RETURN_ON_ERROR(tr_ota_add_uri(&uris[i]), TAG, "uri");
    }
    return shot ? ESP_OK : ESP_ERR_NO_MEM;
}
