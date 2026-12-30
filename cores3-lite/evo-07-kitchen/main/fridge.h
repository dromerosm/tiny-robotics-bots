// fridge: the board on a fridge door. It collects the motion sensor's
// readings, gives them to a door detector and keeps what the Home card shows.
//
// Two detectors, one at a time:
//   door.c     the gyroscope adds up the door's turn. Used with USB power,
//              where the gyroscope's 0.7 mA does not matter.
//   door_nn.c  a small neural network on the accelerometer alone, in its low
//              power mode. Used on battery.
#pragma once

#include <stdbool.h>
#include "door.h"

typedef struct {
    bool sensor;  // the motion sensor answers
    bool upright; // on a door or a wall, not lying flat
    bool open;
    int open_s;    // how long it has been open
    int count;     // times opened today
    int last_s;    // how long the last opening lasted
    int longest_s; // the longest one today
    float angle;   // degrees from closed (0 without the gyroscope)
    bool gyro;     // which detector: door.c (true) or door_nn.c
    float hz;      // readings a second over the last 10 s (50 is right)
    int lost;      // times the sensor's queue ran over since boot
    int same;      // readings equal to the one before, since boot
    float score;   // door_nn's last event: how sure it was, 0 to 1
} fridge_t;

// From the ui task, every pass: it empties the sensor's queue. Returns what
// just happened, DOOR_NONE most of the time.
door_event_t fridge_tick(void);
void fridge_get(fridge_t *out);
// Which detector to use from now on. The door counts as closed after a change.
void fridge_use_gyro(bool gyro);
// While a recording runs (record.c): the accelerometer alone, as on battery,
// every reading goes to the recording, and no detector runs.
void fridge_record(bool on);
// For tests: as if the door opened or closed now.
void fridge_test(bool open);
