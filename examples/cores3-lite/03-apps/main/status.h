// status: the board's state for the screens, read when asked.
#pragma once

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    bool battery;    // a battery answers on the power chip
    int percent, mv; // its fuel gauge and voltage
    bool usb;
    int usb_mv;
    const char *charge; // "standby", "charging" or "discharging"
    bool online;
    char ssid[33];
    int rssi;
    char ip[16];
    long uptime_s;
    float chip_c;   // ESP32-S3 temperature, NAN if not known
    bool clock_set; // the BM8563 has a time
    char time[6];   // "18:42", local time
} status_t;

// The system clock from the BM8563 (it keeps UTC), and the time zone.
void status_init(void);
void status_get(status_t *s);
// One short line for the menu: "18:42  -27 dBm  100%".
void status_line(char *text, size_t size);
