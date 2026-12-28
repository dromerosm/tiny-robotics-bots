// door: is the fridge door open? From the gyroscope and the accelerometer of
// a board that sticks to the door.
//
// A door turns around its hinges, which stand upright. So the board turns
// around the line of gravity, and the gyroscope's rate around that line,
// added up over time, is the door's angle. The same turn does not change
// where gravity points for the board: a board that is picked up tilts, a
// board on a door does not.
//
// Plain C with no ESP-IDF in it: tests/host/test_door.c feeds it readings.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define DOOR_OPEN_DEG    10.0f // further than this from closed: the door is open
#define DOOR_CLOSE_DEG   5.0f  // back within this: closed again
#define DOOR_LEFT_OPEN_S 60    // open this long: somebody forgot it
#define DOOR_GIVE_UP_S   1800  // open for half an hour: a close was missed

typedef enum { DOOR_NONE, DOOR_OPENED, DOOR_CLOSED, DOOR_LEFT_OPEN } door_event_t;

typedef struct {
    // What the apps read.
    bool upright; // the board is on a wall or a door, not lying flat
    bool open;
    float angle;       // degrees from closed
    int count;         // times it was opened, since door_init or door_new_day
    int last_open_s;   // how long the last opening lasted
    int longest_s;     // the longest one
    int64_t opened_ms; // when it was last opened (the clock of door_update)
    // Its own.
    float gravity[3]; // where down is for the board, slowly followed
    float bias;       // the gyroscope's reading when nothing turns
    float last_rate;
    float win_min, win_max, win_sum; // the rate over the last second
    int win_n;
    int64_t win_ms, last_ms, jolt_ms, still_ms;
    float side; // +1 or -1: the way it opened
    bool warned, have_gravity, jolted;
} door_t;

void door_init(door_t *d);

// One reading, 20 to 50 times a second: gyro in degrees per second and accel
// in g, in the board's own axes (z out of the screen), and the time in ms.
door_event_t door_update(door_t *d, const float gyro[3], const float accel[3], int64_t now_ms);

// How long it has been open, in seconds; 0 when closed.
int door_open_s(const door_t *d, int64_t now_ms);

// A new day: the count and the longest opening start again.
void door_new_day(door_t *d);
