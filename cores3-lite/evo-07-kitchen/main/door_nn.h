// door_nn: did the fridge door just open or close? From the accelerometer
// alone, with a tiny neural network.
//
// The board sticks to the door. A door that opens pushes the board out and
// then holds it back; one that closes does the reverse, and ends with a knock.
// The network looks at the last seconds and says which move just ended, if any.
// It only runs while something moves, so a still door costs almost nothing.
//
// The weights are in door_model.h, made by tools/door-nn, which has the same
// logic in Python. Change one and you must change the other: the test
// tests/host/test_door_nn.c compares them.
//
// Plain C with no ESP-IDF in it, no memory of its own and no globals.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define DOOR_NN_RATE 50  // samples a second
#define DOOR_NN_RING 192 // samples kept: 3.8 s, the longest window of any model we try
#define DOOR_NN_WORK 368 // floats in each of the network's two work buffers

typedef enum { DOOR_NN_NONE, DOOR_NN_OPENING, DOOR_NN_CLOSING } door_nn_event_t;

typedef struct door_nn {
    // What the last run of the network said: none, opening, closing. For logs
    // and tests.
    float p[3];
    uint32_t runs; // how many times it ran
    // Its own.
    float score;
    int16_t ring[DOOR_NN_RING][3];
    int32_t slow[3], fast[3]; // the readings followed slowly and fast, times 256
    int32_t ref[3];           // where down was when the board was last at rest
    uint32_t n;               // samples so far
    uint32_t last_run;        // the sample of the last run
    uint32_t last_event;      // and of the last event
    int16_t head;             // the oldest sample in the ring
    int16_t filled;
    int16_t awake; // samples left before it sleeps
    int16_t still; // samples at rest in a row
    bool upright;
    bool ran;           // last_run is set
    uint8_t last_class; // of the last event; 0 before the first one
    uint8_t streak[3];
    bool armed[3];
    float work[2][DOOR_NN_WORK];
} door_nn_t;

// Also call it after a gap in the samples (a FIFO that overflowed).
void door_nn_init(door_nn_t *s);

// One raw sample (x, y, z; 4096 LSB per g) at 50 Hz, z out of the screen.
// Returns an event at most once per move, about 0.3 s after the move ends.
door_nn_event_t door_nn_feed(door_nn_t *s, const int16_t xyz[3]);

// On a door and not being handled. False for the first 1.5 s, and again until
// the board has been at rest for 1.5 s after somebody moved it.
bool door_nn_upright(const door_nn_t *s);

// The probability (0 to 1) of the last event, for logs.
float door_nn_last_score(const door_nn_t *s);
