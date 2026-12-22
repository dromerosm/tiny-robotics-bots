// Test-only stand-in for ESP-IDF's esp_timer: the test sets the time.
#pragma once
#include <stdint.h>
extern int64_t shim_now_us;
static inline int64_t esp_timer_get_time(void)
{
    return shim_now_us;
}
