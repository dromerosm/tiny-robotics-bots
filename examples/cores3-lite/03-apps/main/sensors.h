// sensors: accel, light, distance and compass for the apps (sensors.c).
#pragma once

#include <stdbool.h>

#define SENSORS_NONE (-100) // sensors_distance(): no sensor, or no reading

// After tr_sensors_init(). Looks for the ToF4M and tests the compass.
void sensors_start(void);

bool sensors_accel(float g[3]); // x, y, z in g; lying face up, z is +1
float sensors_imu_temp(void);   // BMI270, degrees C, NAN if unknown
float sensors_lux(void);        // -1 if the light sensor does not answer
// Millimetres, -1 nothing in range, -2 too close, or SENSORS_NONE.
int sensors_distance(void);
bool sensors_has_distance(void);
bool sensors_has_compass(void);
bool sensors_heading(float *degrees); // false if there is no compass
