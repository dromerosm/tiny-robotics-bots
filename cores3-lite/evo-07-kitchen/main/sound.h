// sound: short sounds from the speaker, played by their own task so the
// screen never waits. The amplifier pauses after 2 s of silence.
#pragma once

#include <stdbool.h>
#include "esp_err.h"

esp_err_t sound_start(void);
void sound_click(void);          // a short tick, for taps
void sound_beep(int hz, int ms); // a tone
void sound_alarm(void);          // three loud beeps: a timer ended
