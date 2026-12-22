// Differential test: evo-06-video's srtp.c against libSRTP, the reference implementation. Random
// keys, streams and packets (CSRCs, header extensions, sequence numbers that roll over 65535):
//   1. our srtp_protect must give the same bytes as libSRTP's srtp_protect;
//   2. what libSRTP protects, our srtp_unprotect must open to the same plain packet;
//   3. what libSRTP protects as SRTCP, our srtcp_unprotect must open to the same RTCP.
// Needs libsrtp2 (Debian/Ubuntu: libsrtp2-dev). Built by scripts/fuzz.sh.
#include <srtp2/srtp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Ours uses the same names as libSRTP: rename ours in this file.
#define srtp_t          our_srtp_t
#define srtp_rx_t       our_srtp_rx_t
#define srtp_init       our_srtp_init
#define srtp_free       our_srtp_free
#define srtp_protect    our_srtp_protect
#define srtp_unprotect  our_srtp_unprotect
#define srtcp_unprotect our_srtcp_unprotect
#include "../host/shim/psa_shim.c"
#include "../../cores3-lite/evo-06-video/main/srtp.c"
#undef srtp_t
#undef srtp_rx_t
#undef srtp_init
#undef srtp_free
#undef srtp_protect
#undef srtp_unprotect
#undef srtcp_unprotect

static uint32_t seed = 2026;
static uint32_t rnd(void)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}

static int failures;
static long packets, rtcps;

static void fail(const char *what, int stream, int i)
{
    if (failures++ < 10)
        printf("  FAIL: %s (stream %d, packet %d)\n", what, stream, i);
}

int main(int argc, char **argv)
{
    int streams = argc > 1 ? atoi(argv[1]) : 300;
    if (srtp_init() != srtp_err_status_ok) {
        printf("libsrtp init failed\n");
        return 1;
    }
    printf("diff_srtp: libsrtp %s, %d streams\n", srtp_get_version_string(), streams);
    for (int st = 0; st < streams; st++) {
        uint8_t master[30];
        for (int i = 0; i < 30; i++)
            master[i] = (uint8_t)rnd();
        srtp_policy_t pol;
        memset(&pol, 0, sizeof pol);
        srtp_crypto_policy_set_aes_cm_128_hmac_sha1_80(&pol.rtp);
        srtp_crypto_policy_set_aes_cm_128_hmac_sha1_80(&pol.rtcp);
        pol.ssrc.type = ssrc_any_outbound;
        pol.key = master;
        pol.window_size = 1024;
        srtp_t lib;
        if (srtp_create(&lib, &pol) != srtp_err_status_ok) {
            printf("srtp_create failed\n");
            return 1;
        }
        our_srtp_t ours;
        our_srtp_init(&ours, master, master + 16);
        our_srtp_rx_t rx = {0};

        uint32_t ssrc = rnd();
        uint16_t seq = st % 4 == 0 ? (uint16_t)(65535 - rnd() % 200) : (uint16_t)rnd();
        // libSRTP starts each stream at ROC 0; the receiver's estimate starts from the first
        // packet.
        uint32_t roc = 0;
        for (int i = 0; i < 400; i++, seq++) {
            if (i && seq == 0)
                roc++;
            uint8_t plain[1600], a[1600 + 16], b[1600 + 16];
            int cc = rnd() % 3 ? 0 : (int)(rnd() % 16), x = rnd() % 4 == 0;
            int n = 0;
            plain[n++] = (uint8_t)(0x80 | (x ? 0x10 : 0) | cc);
            plain[n++] = (uint8_t)(rnd() & 0xff);
            plain[n++] = seq >> 8;
            plain[n++] = (uint8_t)seq;
            uint32_t ts = rnd();
            for (int k = 3; k >= 0; k--)
                plain[n++] = (uint8_t)(ts >> (8 * k));
            for (int k = 3; k >= 0; k--)
                plain[n++] = (uint8_t)(ssrc >> (8 * k));
            for (int k = 0; k < 4 * cc; k++)
                plain[n++] = (uint8_t)rnd();
            if (x) {
                int words = (int)(rnd() % 4);
                plain[n++] = 0xbe;
                plain[n++] = 0xde;
                plain[n++] = 0;
                plain[n++] = (uint8_t)words;
                for (int k = 0; k < 4 * words; k++)
                    plain[n++] = (uint8_t)rnd();
            }
            int pay = (int)(rnd() % 1200);
            for (int k = 0; k < pay; k++)
                plain[n++] = (uint8_t)rnd();

            memcpy(a, plain, n);
            int la = n;
            if (srtp_protect(lib, a, &la) != srtp_err_status_ok) {
                fail("libsrtp protect", st, i);
                continue;
            }
            memcpy(b, plain, n);
            int lb = our_srtp_protect(&ours, b, n, roc);
            if (lb != la || memcmp(a, b, la))
                fail("our protect differs from libsrtp", st, i);

            int lu = our_srtp_unprotect(&ours, &rx, a, la);
            if (lu != n || memcmp(a, plain, n))
                fail("our unprotect of a libsrtp packet", st, i);
            packets++;

            if (i % 10 == 0) { // an RTCP receiver report from the same session
                uint8_t r[64 + 16], rp[64];
                int rn = 8 + 24;
                rp[0] = 0x81;
                rp[1] = 201;
                rp[2] = 0;
                rp[3] = 7;
                for (int k = 3; k >= 0; k--)
                    rp[4 + 3 - k] = (uint8_t)(ssrc >> (8 * k));
                for (int k = 8; k < rn; k++)
                    rp[k] = (uint8_t)rnd();
                memcpy(r, rp, rn);
                int lr = rn;
                if (srtp_protect_rtcp(lib, r, &lr) != srtp_err_status_ok) {
                    fail("libsrtp protect_rtcp", st, i);
                    continue;
                }
                int lo = our_srtcp_unprotect(&ours, r, lr);
                if (lo != rn || memcmp(r, rp, rn))
                    fail("our srtcp_unprotect of a libsrtp packet", st, i);
                rtcps++;
            }
        }
        srtp_dealloc(lib);
        our_srtp_free(&ours);
    }
    srtp_shutdown();
    if (failures) {
        printf("diff_srtp: %d failure(s)\n", failures);
        return 1;
    }
    printf("diff_srtp: ok, %ld SRTP and %ld SRTCP packets identical to libsrtp\n", packets, rtcps);
    return 0;
}
