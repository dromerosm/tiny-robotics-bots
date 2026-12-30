// face: see face.h.
#include "face.h"

#include <new>
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "human_face_detect.hpp"

static HumanFaceDetect *detect;

// The weights go to PSRAM on their own, but loading the model also makes about 4,300 small C++
// objects, and a small new comes from the internal RAM. The ones that stay took 15 KB of it. So
// while a task loads the model, its news go to PSRAM; the news of the other tasks do not change.
// The linker sends every new here (--wrap in CMakeLists.txt).
static TaskHandle_t loading; // the task that loads the model now, or NULL
extern "C" void *__real__Znwj(size_t size);
extern "C" void *__wrap__Znwj(size_t size)
{
    if (loading && loading == xTaskGetCurrentTaskHandle()) {
        void *p = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (p) {
            return p;
        }
    }
    return __real__Znwj(size);
}
// The score each model needs, 0 to 1. Espressif's default is 0.5 for both.
// The first model (MSR) finds places that may be a face, the second (MNP)
// checks each one. With MSR at 0.35, a face 3 m away in a dim room was found
// in 14 finds in 35 s, against 5 at 0.5 (2026-12-02). MNP stays at 0.5, so
// each place still gets the same check. Kept here, so a new model after a
// talk gets them too.
static float msr_thr = 0.35f, mnp_thr = 0.5f;

esp_err_t face_start(void)
{
    if (!detect) {
        // Load now (not lazily) so the first frame is not slow.
        loading = xTaskGetCurrentTaskHandle();
        detect = new (std::nothrow) HumanFaceDetect(HumanFaceDetect::MSRMNP_S8_V1, false);
        loading = NULL;
    }
    if (!detect) {
        return ESP_ERR_NO_MEM;
    }
    detect->set_score_thr(msr_thr, 0);
    detect->set_score_thr(mnp_thr, 1);
    // The size the first model (MSR) works at: each frame is resized to it.
    static bool told;
    dl::Model *msr = detect->get_raw_model(0);
    if (!told && msr) {
        told = true;
        for (const auto &in : msr->get_inputs()) {
            const auto &sh = in.second->shape;
            ESP_LOGI("face", "MSR input %s: %d x %d x %d", in.first.c_str(),
                     sh.size() > 1 ? sh[1] : 0, sh.size() > 2 ? sh[2] : 0,
                     sh.size() > 3 ? sh[3] : 0);
        }
    }
    return ESP_OK;
}

void face_set_scores(float msr, float mnp)
{
    if (msr > 0 && msr < 1) {
        msr_thr = msr;
    }
    if (mnp > 0 && mnp < 1) {
        mnp_thr = mnp;
    }
    if (detect) {
        detect->set_score_thr(msr_thr, 0);
        detect->set_score_thr(mnp_thr, 1);
    }
}

void face_scores(float *msr, float *mnp)
{
    *msr = msr_thr;
    *mnp = mnp_thr;
}

void face_stop(void)
{
    delete detect;
    detect = nullptr;
}

int face_find(const uint8_t *rgb565, int w, int h, face_box_t *boxes, int max)
{
    if (!detect) {
        return 0;
    }
    const dl::image::img_t img = {
        .data = (void *)rgb565,
        .width = (uint16_t)w,
        .height = (uint16_t)h,
        .pix_type = dl::image::DL_IMAGE_PIX_TYPE_RGB565BE,
    };
    // Keep the biggest faces, biggest first: the biggest is usually the
    // closest person, and that is the one the head follows.
    int n = 0;
    for (const auto &r : detect->run(img)) {
        if (r.box.size() < 4) {
            continue;
        }
        const face_box_t b = {r.box[0], r.box[1], r.box[2], r.box[3], r.score};
        const int area = (b.x1 - b.x0) * (b.y1 - b.y0);
        int at = n < max ? n++ : max; // where it goes; max: smaller than all kept
        while (at > 0 &&
               (boxes[at - 1].x1 - boxes[at - 1].x0) * (boxes[at - 1].y1 - boxes[at - 1].y0) <
                   area) {
            if (at < max) {
                boxes[at] = boxes[at - 1];
            }
            at--;
        }
        if (at < max) {
            boxes[at] = b;
        }
    }
    return n;
}
