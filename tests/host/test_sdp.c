// Host unit tests for evo-06-video's sdp.c, which reads the peer's SDP answer: ICE credentials, the
// DTLS fingerprint, a=setup and the candidates. Then many mutated answers. Run with
// scripts/test-host.sh (AddressSanitizer and UndefinedBehaviorSanitizer).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../cores3-lite/evo-06-video/main/sdp.c"

static int failures = 0;

#define CHECK(cond, msg)                                                                           \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            printf("  FAIL: %s (line %d)\n", msg, __LINE__);                                       \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

#define FP                                                                                         \
    "a=fingerprint:sha-256 "                                                                       \
    "0A:1B:2C:3D:4E:5F:60:71:82:93:A4:B5:C6:D7:E8:F9:0A:1B:2C:3D:4E:5F:60:71:82:93:A4:B5:C6:D7:"  \
    "E8:F9\r\n"

// The shape of a GPT-Live answer (addresses from the documentation ranges).
static const char *ANSWER = "v=0\r\n"
                            "o=- 1 2 IN IP4 127.0.0.1\r\n"
                            "s=-\r\n"
                            "t=0 0\r\n"
                            "a=group:BUNDLE 0 1 2\r\n"
                            "m=audio 9 UDP/TLS/RTP/SAVPF 111 0\r\n"
                            "c=IN IP4 0.0.0.0\r\n"
                            "a=ice-ufrag:AbCd\r\n"
                            "a=ice-pwd:0123456789abcdefghijkl\r\n" FP "a=setup:passive\r\n"
                            "a=candidate:1 1 udp 2130706431 203.0.113.7 3478 typ host\r\n"
                            "a=candidate:2 1 tcp 1518280447 203.0.113.7 443 typ host tcptype passive\r\n"
                            "a=candidate:3 1 udp 2130706431 2001:db8::1 3478 typ host\r\n"
                            "a=candidate:4 2 udp 2130706430 203.0.113.8 3479 typ host\r\n"
                            "a=candidate:5 1 UDP 2130706429 198.51.100.4 3478 typ host\r\n"
                            "m=video 9 UDP/TLS/RTP/SAVPF 102\r\n"
                            "a=setup:passive\r\n"
                            "m=application 9 UDP/DTLS/SCTP webrtc-datachannel\r\n"
                            "a=setup:passive\r\n";

static int parse(const char *text, sdp_answer_t *a, char *why)
{
    char *s = strdup(text);
    int r = sdp_answer(s, a, why, 64);
    free(s);
    return r;
}

static void test_answer(void)
{
    sdp_answer_t a;
    char why[64] = "";
    CHECK(parse(ANSWER, &a, why) == 0, "a GPT-Live-like answer is accepted");
    CHECK(!strcmp(a.ufrag, "AbCd") && !strcmp(a.pwd, "0123456789abcdefghijkl"), "ICE credentials");
    CHECK(!strcmp(a.audio, "9 UDP/TLS/RTP/SAVPF 111 0"), "the audio line");
    CHECK(a.fp[0] == 0x0a && a.fp[1] == 0x1b && a.fp[31] == 0xf9, "the fingerprint bytes");
    CHECK(a.ncand == 2, "only IPv4 UDP candidates of component 1");
    char ip[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &a.cand[0].sin_addr, ip, sizeof ip);
    CHECK(!strcmp(ip, "203.0.113.7") && ntohs(a.cand[0].sin_port) == 3478, "first candidate");
    inet_ntop(AF_INET, &a.cand[1].sin_addr, ip, sizeof ip);
    CHECK(!strcmp(ip, "198.51.100.4"), "UDP in capitals is taken too");
}

static void test_refused(void)
{
    sdp_answer_t a;
    char why[64], buf[4096];
    const char *ok = ANSWER;

#define WITHOUT(line)                                                                              \
    do {                                                                                           \
        strcpy(buf, ok);                                                                           \
        char *p = strstr(buf, line);                                                               \
        memmove(p, p + strlen(line), strlen(p + strlen(line)) + 1);                                \
    } while (0)

    WITHOUT(FP);
    CHECK(parse(buf, &a, why) == -1 && !strcmp(why, "no ice or fingerprint"), "no fingerprint");
    WITHOUT("a=ice-pwd:0123456789abcdefghijkl\r\n");
    CHECK(parse(buf, &a, why) == -1, "no ICE password");

    strcpy(buf, ok);
    strcpy(strstr(buf, "a=setup:passive"), "a=setup:active\r\n");
    CHECK(parse(buf, &a, why) == -1 && !strcmp(why, "setup not passive"), "setup active");

    strcpy(buf, ok);
    strstr(buf, "E8:F9\r\n")[4] = 'G'; // not hex
    CHECK(parse(buf, &a, why) == -1 && !strcmp(why, "fingerprint"), "a fingerprint with a G");
    strcpy(buf, ok);
    char *f = strstr(buf, ":E8:F9\r\n");
    memmove(f, f + 3, strlen(f + 3) + 1); // 31 pairs
    CHECK(parse(buf, &a, why) == -1, "a short fingerprint");

    strcpy(buf, ok);
    char *c = strstr(buf, "203.0.113.7 3478");
    memcpy(c + 12, "0   ", 4); // port 0
    c = strstr(buf, "198.51.100.4 3478");
    memcpy(c + 13, "99999", 5); // port too large
    CHECK(parse(buf, &a, why) == -1 && !strcmp(why, "no IPv4 UDP candidate"),
          "ports out of range are not taken");
}

static void test_limits(void)
{
    // Twenty candidates: only SDP_MAX_CAND are kept. A very long ufrag is cut, not overflowed.
    static char buf[16384];
    char *p = buf, *end = buf + sizeof buf;
    p += snprintf(p, end - p, "m=audio 9 UDP/TLS/RTP/SAVPF 111 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0\r\n");
    p += snprintf(p, end - p, "a=ice-ufrag:");
    for (int i = 0; i < 500; i++)
        *p++ = 'u'; // well under sizeof buf
    p += snprintf(p, end - p, "\r\na=ice-pwd:");
    for (int i = 0; i < 900; i++)
        *p++ = 'p';
    p += snprintf(p, end - p, "\r\n" FP "a=setup:passive\r\n");
    for (int i = 0; i < 20; i++)
        p += snprintf(p, end - p, "a=candidate:%d 1 udp 1 192.0.2.%d %d typ host\r\n", i, i + 1, 1000 + i);
    sdp_answer_t a;
    char why[64];
    CHECK(parse(buf, &a, why) == 0, "a long answer is read");
    CHECK(a.ncand == SDP_MAX_CAND, "candidates capped at SDP_MAX_CAND");
    CHECK(strlen(a.ufrag) == sizeof a.ufrag - 1 && strlen(a.pwd) == sizeof a.pwd - 1,
          "long credentials are cut to fit");
    CHECK(strlen(a.audio) == sizeof a.audio - 1, "a long audio line is cut to fit");
}

static uint32_t seed = 99;
static uint32_t rnd(void)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}

// Mutated answers: random bytes changed, lines cut, separators removed. Each in a buffer of
// exactly its size, so AddressSanitizer reports any read or write outside it.
static void test_robustness(void)
{
    int n0 = (int)strlen(ANSWER), accepted = 0;
    for (int i = 0; i < 100000; i++) {
        int n = (int)(rnd() % (n0 + 1));
        char *s = malloc(n + 1);
        memcpy(s, ANSWER, n);
        s[n] = 0;
        for (int f = (int)(rnd() % 8); f > 0 && n; f--) {
            int at = (int)(rnd() % n);
            static const char pool[] = ": \r\n0aZ.%-";
            s[at] = rnd() % 2 ? pool[rnd() % (sizeof pool - 1)] : (char)(1 + rnd() % 255);
        }
        sdp_answer_t a;
        char why[64];
        accepted += sdp_answer(s, &a, why, sizeof why) == 0;
        CHECK(a.ncand >= 0 && a.ncand <= SDP_MAX_CAND, "ncand in range");
        free(s);
    }
    CHECK(accepted > 0, "some mutated answers are still valid");
}

int main(void)
{
    printf("test_sdp\n");
    test_answer();
    test_refused();
    test_limits();
    test_robustness();
    if (failures) {
        printf("test_sdp: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_sdp: ok\n");
    return 0;
}
