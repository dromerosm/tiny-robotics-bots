// Host tests for stackchan/evo-21-live's movement limit, which follows the camera's noise.
#include <assert.h>
#include <stdio.h>
#include "../../stackchan/evo-21-live/main/noise.h"

int main(void)
{
    // No noise measured yet, and a quiet picture: the limit as it was set.
    assert(noise_diff(10, -1) == 10);
    assert(noise_diff(10, 0) == 10);
    assert(noise_diff(10, 25) == 10);  // the driver's gain
    assert(noise_diff(10, 63) == 10);  // more gain, an empty dark room
    assert(noise_diff(10, 125) == 10); // 8 x 1.25 is 10
    // More noise: the limit goes up with it, rounded up.
    assert(noise_diff(10, 126) == 11);
    assert(noise_diff(10, 181) == 15);
    // Never more than twice the limit that was set.
    assert(noise_diff(10, 250) == 20);
    assert(noise_diff(10, 900) == 20);
    assert(noise_diff(16, 900) == 32);
    printf("noise host tests\nall checks passed\n");
    return 0;
}
