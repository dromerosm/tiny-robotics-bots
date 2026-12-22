// libFuzzer target for evo-06-video's sdp.c: any text as the peer's SDP answer.
#include <stdlib.h>
#include <string.h>
#include "../../cores3-lite/evo-06-video/main/sdp.c"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size > 16384)
        return 0;
    char *s = malloc(size + 1); // the board's answer buffer ends with a zero
    memcpy(s, data, size);
    s[size] = 0;
    sdp_answer_t a;
    char why[64];
    sdp_answer(s, &a, why, sizeof why);
    free(s);
    return 0;
}
