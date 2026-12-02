// Host unit tests for tr_guard (Host header check, secret compare). Run with
// scripts/test-host.sh. The source is included, so the script needs no entry.
#include <stdio.h>
#include <string.h>
#include "../../components/tr_ota/tr_guard.c"

static int failures = 0;

#define CHECK(cond, msg)                                                                           \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            printf("  FAIL: %s (line %d)\n", msg, __LINE__);                                       \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

static bool host(const char *h, const char *ip)
{
    const char *ips[] = {ip};
    return tr_guard_host_match(h, "bala2", ips, 1);
}

static void test_host_names(void)
{
    CHECK(host("bala2.local", NULL), "mDNS name");
    CHECK(host("BALA2.Local", NULL), "mDNS name, any case");
    CHECK(host("bala2.local:80", NULL), "with a port");
    CHECK(host("bala2.local.", NULL), "with the final dot");
    CHECK(host("bala2.local.:8080", NULL), "final dot and port");
    CHECK(host("localhost:8080", NULL), "localhost (emulator)");
    CHECK(host("127.0.0.1", NULL), "loopback");
    CHECK(host(NULL, NULL), "no Host header passes");
    CHECK(host("", NULL), "empty Host passes as no header");
}

static void test_host_ip(void)
{
    CHECK(host("192.168.4.1", "192.168.4.1"), "own address");
    CHECK(host("192.168.4.1:80", "192.168.4.1"), "own address with port");
    CHECK(!host("192.168.4.10", "192.168.4.1"), "a longer address");
    CHECK(!host("192.168.4.", "192.168.4.1"), "a shorter address");
    CHECK(!host("192.168.4.1", NULL), "no address known yet");
    CHECK(!host("192.168.4.1", ""), "empty address");
}

static void test_host_rebinding(void)
{
    CHECK(!host("evil.example", "10.0.0.2"), "another site");
    CHECK(!host("bala2.local.evil.example", NULL), "our name as a prefix");
    CHECK(!host("xbala2.local", NULL), "our name as a suffix");
    CHECK(!host("bala2", NULL), "name without .local");
    CHECK(!host("stackchan.local", NULL), "another robot's name");
    CHECK(!host(":80", NULL), "only a port");
    CHECK(!host(".", NULL), "only a dot");
    CHECK(!host("[::1]:80", NULL), "IPv6 literal");
    CHECK(!host("localhost.evil", NULL), "localhost as a prefix");
    CHECK(!tr_guard_host_match("bala2.local", "", NULL, 0), "no name set");
    CHECK(tr_guard_host_match("localhost", NULL, NULL, 0), "no name, no addresses, localhost");
}

static void test_secret(void)
{
    const char *s = "abcdefghijkmnpqr";
    CHECK(tr_guard_secret_equal(s, 16, s), "same secret");
    CHECK(!tr_guard_secret_equal("abcdefghijkmnpqx", 16, s), "last character wrong");
    CHECK(!tr_guard_secret_equal("xbcdefghijkmnpqr", 16, s), "first character wrong");
    CHECK(!tr_guard_secret_equal("abcdefghijkmnpq", 15, s), "one short");
    CHECK(!tr_guard_secret_equal("abcdefghijkmnpqrs", 17, s), "one long");
    CHECK(tr_guard_secret_equal("abcdefghijkmnpqrs", 16, s), "only given_len bytes count");
    CHECK(!tr_guard_secret_equal("", 0, ""), "empty secret never matches");
    CHECK(!tr_guard_secret_equal(NULL, 0, s), "no value");
    CHECK(!tr_guard_secret_equal(s, 16, NULL), "no secret");
    char with_nul[16];
    memcpy(with_nul, s, 16);
    with_nul[8] = 0;
    CHECK(!tr_guard_secret_equal(with_nul, 16, s), "a 0 inside the value");
}

int main(void)
{
    test_host_names();
    test_host_ip();
    test_host_rebinding();
    test_secret();
    if (failures) {
        printf("test_guard: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_guard: all passed\n");
    return 0;
}
