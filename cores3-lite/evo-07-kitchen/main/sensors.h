// sensors: accel, gyro, light and proximity for the apps (sensors.c).
#pragma once

#include <stdbool.h>

// After tr_sensors_init(). Sets up the proximity sensor.
void sensors_start(void);

bool sensors_accel(float g[3]);  // x, y, z in g; lying face up, z is +1
bool sensors_gyro(float dps[3]); // x, y, z in degrees per second
float sensors_imu_temp(void);    // BMI270, degrees C, NAN if unknown
float sensors_lux(void);         // -1 if the light sensor does not answer
// 0 (nothing) to 2047 (very near), -1 no answer, -2 saturated by strong light.
int sensors_proximity(void);
