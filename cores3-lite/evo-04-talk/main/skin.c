// skin: see skin.h.
//
// A skin is a 32-byte header (skin_hdr_t, written by skin/make_skin.py) and
// RGB565 pictures in the screen's byte order: the whole screen, the eye
// frames, the mouth frames and the menu icon. The private skin lives in the
// "skin" partition (512 KB, just after the photos), declared at run time as
// photos.c does, and mapped into memory, so it is drawn straight from flash.
//
//   GET  /skin             which skin is in use
//   POST /skin             (token) a skin as the body (make_skin.py's file)
//   POST /skin?delete=1    (token) back to the built-in knight
#include "skin.h"
#include <stdio.h>
#include <string.h>
#include "esp_check.h"
#include "esp_flash.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "gfx.h"
#include "tr_ota.h"

static const char *TAG = "skin";
#define SKIN_OFFSET 0xb00000 // after photos (0xa00000, 1 MB)
#define SKIN_SIZE   0x80000

typedef struct __attribute__((packed)) {
    char magic[4]; // "SKN1"
    uint32_t size; // header and pictures
    uint16_t n_eyes, n_mouths;
    uint16_t ex, ey, ew, eh;
    uint16_t mx, my, mw, mh;
    uint16_t iw, ih;
} skin_hdr_t;

extern const uint8_t helmet_start[] asm("_binary_skin_helmet_bin_start");
extern const uint8_t helmet_end[] asm("_binary_skin_helmet_bin_end");

static const esp_partition_t *part;
static const uint8_t *map;
static esp_partition_mmap_handle_t map_handle;
static const uint8_t *volatile cur; // the skin in use
static volatile int generation;

// True if the skin at p (len bytes there at most) is whole and fits the screen.
static bool valid(const uint8_t *p, size_t len)
{
    skin_hdr_t h;
    if (!p || len < sizeof(h)) {
        return false;
    }
    memcpy(&h, p, sizeof(h));
    const size_t need = sizeof(h) + 2 * ((size_t)GFX_W * GFX_H + (size_t)h.n_eyes * h.ew * h.eh +
                                         (size_t)h.n_mouths * h.mw * h.mh + (size_t)h.iw * h.ih);
    return memcmp(h.magic, "SKN1", 4) == 0 && h.size == need && need <= len &&
           h.n_eyes == EYES_N && h.n_mouths >= 2 && h.n_mouths <= 8 && h.ex + h.ew <= GFX_W &&
           h.ey + h.eh <= GFX_H && h.mx + h.mw <= GFX_W && h.my + h.mh <= GFX_H && h.iw <= 140 &&
           h.ih <= 110;
}

static void use(const uint8_t *p)
{
    cur = p;
    generation++;
}

static skin_hdr_t hdr(void)
{
    skin_hdr_t h;
    memcpy(&h, cur, sizeof(h));
    return h;
}

int skin_generation(void)
{
    return generation;
}

// Copy a w x h picture to the canvas at x, y (memcpy per row: the data in
// flash may not be 2-byte aligned).
static void blit(const uint8_t *src, int x, int y, int w, int h)
{
    for (int j = 0; j < h; j++) {
        memcpy(gfx + (y + j) * GFX_W + x, src + (size_t)j * w * 2, (size_t)w * 2);
    }
}

void skin_draw_base(void)
{
    blit(cur + sizeof(skin_hdr_t), 0, 0, GFX_W, GFX_H);
}

void skin_draw_base_rows(int y, int h)
{
    blit(cur + sizeof(skin_hdr_t) + (size_t)y * GFX_W * 2, 0, y, GFX_W, h);
}

void skin_draw_eyes(eyes_t e)
{
    const skin_hdr_t h = hdr();
    if ((int)e < 0 || (int)e >= h.n_eyes) {
        e = EYES_OPEN;
    }
    const uint8_t *p = cur + sizeof(h) + 2 * (GFX_W * GFX_H + (size_t)e * h.ew * h.eh);
    blit(p, h.ex, h.ey, h.ew, h.eh);
}

void skin_draw_mouth(int n)
{
    const skin_hdr_t h = hdr();
    n = n < 0 ? 0 : n >= h.n_mouths ? h.n_mouths - 1 : n;
    const uint8_t *p = cur + sizeof(h) +
                       2 * (GFX_W * GFX_H + (size_t)h.n_eyes * h.ew * h.eh + (size_t)n * h.mw * h.mh);
    blit(p, h.mx, h.my, h.mw, h.mh);
}

void skin_draw_icon(int cx, int cy)
{
    const skin_hdr_t h = hdr();
    const uint8_t *p = cur + sizeof(h) +
                       2 * (GFX_W * GFX_H + (size_t)h.n_eyes * h.ew * h.eh +
                            (size_t)h.n_mouths * h.mw * h.mh);
    blit(p, cx - h.iw / 2, cy - h.ih / 2, h.iw, h.ih);
}

int skin_icon_h(void)
{
    return hdr().ih;
}

int skin_mouths(void)
{
    return hdr().n_mouths;
}

skin_rect_t skin_eyes_rect(void)
{
    const skin_hdr_t h = hdr();
    return (skin_rect_t){h.ex, h.ey, h.ew, h.eh};
}

skin_rect_t skin_mouth_rect(void)
{
    const skin_hdr_t h = hdr();
    return (skin_rect_t){h.mx, h.my, h.mw, h.mh};
}

static esp_err_t skin_get(httpd_req_t *req)
{
    char text[96];
    snprintf(text, sizeof(text), "skin: %s, %u bytes\n",
             cur == helmet_start ? "built-in knight" : "private (partition skin)",
             (unsigned)hdr().size);
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, text);
}

static esp_err_t skin_post(httpd_req_t *req)
{
    if (!tr_ota_token_ok(req)) {
        return ESP_OK;
    }
    char q[24], v[4];
    const bool del = httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK &&
                     httpd_query_key_value(q, "delete", v, sizeof(v)) == ESP_OK;
    if (!part || !map) {
        tr_ota_send_error(req, "500 Internal Server Error", "no skin partition\n");
        return ESP_OK;
    }
    if (!del && (req->content_len < sizeof(skin_hdr_t) || req->content_len > SKIN_SIZE)) {
        tr_ota_send_error(req, "400 Bad Request", "send a skin from make_skin.py (512 KB at most)\n");
        return ESP_OK;
    }
    // The knight while the partition changes: never draw from erased flash.
    use(helmet_start);
    esp_err_t err = esp_partition_erase_range(part, 0, SKIN_SIZE);
    // The pictures first, the header last: a cut upload leaves no valid skin.
    static uint8_t buf[4096];
    skin_hdr_t h;
    size_t done = 0;
    while (!del && err == ESP_OK && done < req->content_len) {
        const int r = httpd_req_recv(req, (char *)buf, sizeof(buf));
        if (r <= 0) {
            err = ESP_FAIL;
            break;
        }
        int skip = 0; // the part of the header in this piece, kept for the end
        if (done < sizeof(h)) {
            skip = r < (int)(sizeof(h) - done) ? r : (int)(sizeof(h) - done);
            memcpy((uint8_t *)&h + done, buf, skip);
        }
        if (r > skip) {
            err = esp_partition_write(part, done + skip, buf + skip, r - skip);
        }
        done += r;
    }
    if (!del && err == ESP_OK) {
        err = esp_partition_write(part, 0, &h, sizeof(h));
    }
    if (err != ESP_OK) {
        tr_ota_send_error(req, "500 Internal Server Error", esp_err_to_name(err));
        return ESP_OK;
    }
    if (!del && !valid(map, SKIN_SIZE)) {
        esp_partition_erase_range(part, 0, 4096);
        tr_ota_send_error(req, "400 Bad Request", "not a valid skin: check make_skin.py\n");
        return ESP_OK;
    }
    if (!del) {
        use(map);
    }
    ESP_LOGI(TAG, "%s", del ? "private skin deleted" : "private skin saved");
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, del ? "deleted: the knight is back\n" : "saved and in use\n");
}

esp_err_t skin_start(void)
{
    if (!valid(helmet_start, helmet_end - helmet_start)) {
        ESP_LOGE(TAG, "the built-in skin is broken");
        return ESP_ERR_INVALID_STATE;
    }
    use(helmet_start);
    part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x41, "skin");
    if (!part &&
        esp_partition_register_external(esp_flash_default_chip, SKIN_OFFSET, SKIN_SIZE, "skin",
                                        ESP_PARTITION_TYPE_DATA, 0x41, &part) != ESP_OK) {
        part = NULL;
    }
    if (part && esp_partition_mmap(part, 0, part->size, ESP_PARTITION_MMAP_DATA,
                                   (const void **)&map, &map_handle) != ESP_OK) {
        map = NULL;
    }
    if (map && valid(map, SKIN_SIZE)) {
        use(map);
    }
    ESP_LOGI(TAG, "%s", cur == helmet_start ? "built-in knight" : "private skin");
    static const httpd_uri_t uris[] = {
        {.uri = "/skin", .method = HTTP_GET, .handler = skin_get},
        {.uri = "/skin", .method = HTTP_POST, .handler = skin_post},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        ESP_RETURN_ON_ERROR(tr_ota_add_uri(&uris[i]), TAG, "uri");
    }
    return ESP_OK;
}
