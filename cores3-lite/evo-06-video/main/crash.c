// crash: see crash.h. The linker sends every panic through our wrapper
// (-Wl,--wrap=esp_panic_handler, in CMakeLists.txt). It writes the reason,
// the task and the call chain to RTC memory that survives a software
// restart, then goes on to ESP-IDF's own handler. Find the functions with:
//   xtensa-esp32s3-elf-addr2line -pfiaC -e build/video.elf <addresses>
#include "crash.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "esp_attr.h"
#include "esp_cpu_utils.h"
#include "esp_debug_helpers.h"
#include "esp_private/panic_internal.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "xtensa_context.h"

#define MAGIC  0x0C0FFEE6u
#define FRAMES 10

typedef struct {
    uint32_t magic;
    char reason[48];
    char description[48];
    char task[16];
    uint32_t addr, excvaddr, exccause;
    uint32_t pc[FRAMES];
} crash_t;

static RTC_NOINIT_ATTR crash_t last;
static RTC_NOINIT_ATTR struct {
    uint32_t magic;
    char why[160];
} note;

static void copy(char *to, size_t size, const char *from)
{
    size_t i = 0;
    for (; from && from[i] && i + 1 < size; i++) {
        to[i] = from[i];
    }
    to[i] = 0;
}

void __real_esp_panic_handler(panic_info_t *info);

void IRAM_ATTR __wrap_esp_panic_handler(panic_info_t *info)
{
    memset(&last, 0, sizeof(last));
    copy(last.reason, sizeof(last.reason), info->reason);
    copy(last.description, sizeof(last.description), info->description);
    TaskHandle_t t = xTaskGetCurrentTaskHandleForCore(info->core);
    copy(last.task, sizeof(last.task), t ? pcTaskGetName(t) : "?");
    last.addr = (uint32_t)info->addr;
    const XtExcFrame *f = info->frame;
    if (f) {
        last.exccause = f->exccause;
        last.excvaddr = f->excvaddr;
        esp_backtrace_frame_t bt = {.pc = f->pc, .sp = f->a1, .next_pc = f->a0, .exc_frame = f};
        for (int i = 0; i < FRAMES; i++) {
            last.pc[i] = esp_cpu_process_stack_pc(bt.pc);
            if (!bt.next_pc || !esp_backtrace_get_next_frame(&bt)) {
                break;
            }
        }
    }
    last.magic = MAGIC;
    __real_esp_panic_handler(info);
}

void crash_note(const char *why)
{
    copy(note.why, sizeof(note.why), why);
    note.magic = MAGIC;
}

void crash_text(char *text, size_t size)
{
    // The note is for the restart just after it only (an update restarts the same way): taken once,
    // then cleared.
    static char noted[sizeof(note.why)];
    static bool taken;
    if (!taken) {
        taken = true;
        if (note.magic == MAGIC && esp_reset_reason() == ESP_RST_SW) {
            copy(noted, sizeof(noted), note.why);
        }
        note.magic = 0;
    }
    text[0] = 0;
    if (noted[0]) {
        snprintf(text, size, "last restart (asked): %s", noted);
        return;
    }
    if (last.magic != MAGIC || esp_reset_reason() != ESP_RST_PANIC) {
        return;
    }
    int n = snprintf(text, size,
                     "last panic: %s (%s), task %s, address 0x%08lx, exccause %lu, excvaddr "
                     "0x%08lx, backtrace:",
                     last.reason, last.description, last.task, (unsigned long)last.addr,
                     (unsigned long)last.exccause, (unsigned long)last.excvaddr);
    for (int i = 0; i < FRAMES && last.pc[i] && n > 0 && (size_t)n < size; i++) {
        n += snprintf(text + n, size - n, " 0x%08lx", (unsigned long)last.pc[i]);
    }
}
