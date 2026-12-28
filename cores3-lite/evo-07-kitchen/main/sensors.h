// sensors: accel, gyro, light and proximity for the apps (sensors.c).
#pragma once

#include <stdbool.h>
#include <stdint.h>

// After tr_sensors_init(). Sets up the proximity sensor.
void sensors_start(void);

bool sensors_accel(float g[3]);  // x, y, z in g; lying face up, z is +1
bool sensors_gyro(float dps[3]); // x, y, z in degrees per second; false while the gyroscope is off
float sensors_imu_temp(void);    // BMI270, degrees C, NAN if unknown
float sensors_lux(void);         // -1 if the light sensor does not answer
// 0 (nothing) to 2047 (very near), -1 no answer, -2 saturated by strong light.
int sensors_proximity(void);

// The motion sensor's own queue. The BMI270 takes 50 readings a second by
// itself and keeps them, so the chip can sleep and collect them later: no
// reading is lost and they are evenly spaced, which the door detectors need.
// (Its interrupt pins are not wired on this board, so it cannot wake the chip.)
#define SENSORS_MOTION_HZ 50

typedef struct {
    int16_t accel[3]; // 4096 per g
    int16_t gyro[3];  // 16.4 per degree per second; 0 while the gyroscope is off
} sensors_motion_t;

// Starts the queue, or starts it again in the other mode. With the gyroscope
// the sensor takes about 0.7 mA; without it the accelerometer runs in its low
// power mode, at a few tens of uA (Bosch's figures).
bool sensors_motion_start(bool gyro);
// The readings since the last call, oldest first: how many (max at most, call
// again for the rest), or -1 if the sensor does not answer.
int sensors_motion_read(sensors_motion_t *out, int max);
