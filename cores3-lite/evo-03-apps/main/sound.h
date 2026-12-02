// sound: short sounds from the speaker, played by their own task so the
// screen never waits. The amplifier pauses after 2 s of silence.
#pragma once

#include <stdbool.h>
#include "esp_err.h"

esp_err_t sound_start(void);
void sound_click(void);          // a short tick, for taps
void sound_beep(int hz, int ms); // a tone
void sound_shutter(void);        // a camera shutter
// While held, another part (the Talk app) owns the speaker: sounds are
// dropped and the amplifier is left alone.
void sound_hold(bool hold);
