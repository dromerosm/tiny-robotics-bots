// Test-only stand-in for ESP-IDF's esp_random: a fixed-seed generator, so every run is the same.
#pragma once
#include <stddef.h>
#include <stdint.h>
extern uint32_t shim_rand_state;
static inline uint32_t esp_random(void)
{
    uint32_t x = shim_rand_state; // xorshift32
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return shim_rand_state = x;
}
static inline void esp_fill_random(void *buf, size_t n)
{
    uint8_t *p = buf;
    while (n--)
        *p++ = (uint8_t)esp_random();
}
