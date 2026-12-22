// libFuzzer target for evo-06-video's srtp.c: any bytes as an SRTP or SRTCP packet, received and
// sent. Built by scripts/fuzz.sh with AddressSanitizer and UndefinedBehaviorSanitizer.
#include <stdlib.h>
#include <string.h>
#include "../host/shim/psa_shim.c"
#include "../../cores3-lite/evo-06-video/main/srtp.c"

static srtp_t s;
static int ready;

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (!ready) {
        static const uint8_t key[16] = {0xe1, 0xf9, 0x7a, 0x0d, 0x3e, 0x01, 0x8b, 0xe0,
                                        0xd6, 0x4f, 0xa3, 0x2c, 0x06, 0xde, 0x41, 0x39};
        static const uint8_t salt[14] = {0x0e, 0xc6, 0x75, 0xad, 0x49, 0x8a, 0xfe,
                                         0xeb, 0xb6, 0x96, 0x0b, 0x3a, 0xab, 0xe6};
        srtp_init(&s, key, salt);
        ready = 1;
    }
    if (size > 2048)
        return 0;
    int n = (int)size;
    uint8_t *p = malloc(n ? n : 1); // exactly the input: any read past it is reported
    memcpy(p, data, n);
    srtp_rx_t st = {0};
    srtp_unprotect(&s, &st, p, n);
    memcpy(p, data, n);
    srtcp_unprotect(&s, p, n);
    free(p);
    p = malloc(n + 10); // sending: room for the tag, as webrtc.c gives it
    memcpy(p, data, n);
    srtp_protect(&s, p, n, 0);
    free(p);
    return 0;
}
