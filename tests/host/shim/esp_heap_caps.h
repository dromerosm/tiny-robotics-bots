// Test-only stand-in for ESP-IDF's heap_caps: plain malloc, so AddressSanitizer sees every block.
#pragma once
#include <stdlib.h>
#define MALLOC_CAP_SPIRAM   (1 << 10)
#define MALLOC_CAP_INTERNAL (1 << 11)
#define MALLOC_CAP_8BIT     (1 << 2)
static inline void *heap_caps_malloc(size_t n, unsigned caps)
{
    (void)caps;
    return malloc(n);
}
static inline void heap_caps_free(void *p)
{
    free(p);
}
