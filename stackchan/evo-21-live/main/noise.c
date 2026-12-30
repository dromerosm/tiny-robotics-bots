#include "noise.h"

int noise_diff(int diff, int noise100)
{
    if (noise100 < 0) {
        return diff;
    }
    const int by_noise = (noise100 * NOISE_TIMES + 99) / 100; // rounded up
    return by_noise < diff ? diff : by_noise > 2 * diff ? 2 * diff : by_noise;
}
