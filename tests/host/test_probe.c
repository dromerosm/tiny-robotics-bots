#include "../../components/tr_lab_client/probe_rules.h"
#include <assert.h>

static void negative_joins(void)
{
    lab_neg_case_t password = {.ap = "wpa2", .wrong_password = true};
    lab_result_t join = {.done = true, .reason = 15};
    assert(probe_negative(&password, &join, true, false) == INCONCLUSIVE);
    assert(probe_negative(&password, &join, true, true) == PASS);
    join.reason = 202;
    assert(probe_negative(&password, &join, false, false) == INCONCLUSIVE);
    // No fresh Core event (endpoint down, reboot, gap, no match): the Stick's reason is not enough.
    assert(probe_negative(&password, &join, true, false) == INCONCLUSIVE);
    assert(probe_negative(&password, &join, true, true) == PASS);
    assert(probe_negative(&password, &join, false, true) == INCONCLUSIVE);
    join.reason = 210;
    assert(probe_negative(&password, &join, true, false) == INCONCLUSIVE);
    join.joined = join.got_ip = true;
    strcpy(join.ap_profile, "wpa2");
    assert(probe_negative(&password, &join, true, false) == FAIL_UNKNOWN);
    lab_neg_case_t compat = {.ap = "wpa3-compat", .expect_join = true, .auth = "WPA2"};
    strcpy(join.auth, "WPA2");
    assert(probe_negative(&compat, &join, true, false) == INCONCLUSIVE);
    strcpy(join.ap_profile, "wpa3-compat");
    assert(probe_negative(&compat, &join, true, false) == PASS);
    strcpy(join.auth, "WPA3-SAE");
    assert(probe_negative(&compat, &join, true, false) == FAIL_UNKNOWN);
}

static void tls_checks(void)
{
    lab_tls_result_t tls = {.done = true};
    assert(probe_trust(&tls, true, true, false) == INCONCLUSIVE);
    assert(probe_trust(&tls, true, true, true) == PASS);
    assert(probe_trust(&tls, false, true, true) == INCONCLUSIVE);
    tls.connected = true;
    assert(probe_trust(&tls, true, true, false) == FAIL_STICK);
    assert(probe_trust(&tls, true, false, false) == INCONCLUSIVE);
    tls.http_status = 200;
    strcpy(tls.transport, "mtls");
    assert(probe_trust(&tls, true, false, false) == FAIL_CORE);
    assert(probe_trust(&tls, true, false, true) == FAIL_CORE);
    lab_tls_result_t reset = {.done = true, .err = 80};
    assert(probe_trust(&reset, true, false, true) == PASS);
    assert(probe_trust(&reset, false, false, true) == INCONCLUSIVE);
}

static const char head1[] = "boot=9504bc3d built=\"Dec  7 2026 14:39:12\" uptime_ms=189067 "
                            "oldest=1 newest=5 since=0 count=5\n";
static const char events1[] =
    "boot=9504bc3d built=\"Dec  7 2026 14:39:12\" uptime_ms=200000 oldest=1 newest=12 "
    "since=5 count=7\n"
    "n=6 t=1 profile=wpa2 kind=wifi if=lab detail=join 02:00:00:00:00:01 (aid 1) auth=unknown "
    "cipher=unknown sa=unknown\n"
    "n=7 t=2 profile=wpa2 kind=drop if=lab peer=192.168.4.20:5000 local=192.168.4.1:80\n"
    "n=8 t=3 profile=wpa2 kind=drop if=lab peer=192.168.4.2:5001 local=192.168.4.1:8080\n"
    "n=9 t=4 profile=wpa2 kind=drop if=lab peer=192.168.4.2:5002 local=192.168.4.1:80\n"
    "n=10 t=5 profile=wpa2 kind=served if=home peer=10.0.0.9:6000 local=10.0.0.2:80 route=/ap "
    "status=200\n"
    "n=11 t=6 profile=wpa2 kind=wifi if=lab detail=wrong password 02:00:00:00:00:01\n"
    "n=12 t=7 profile=wpa2 kind=wifi if=lab detail=wrong password 02:00:00:00:00:010\n";

static void event_checks(void)
{
    probe_ev_head_t a, b;
    assert(probe_ev_head(head1, &a) && !strcmp(a.boot, "9504bc3d") && a.newest == 5);
    assert(!probe_ev_head("profile: wpa3\n", &b));
    assert(probe_ev_head(events1, &b) && b.since == 5 && b.newest == 12);
    assert(probe_ev_fresh(&a, &b));
    b.oldest = 7; // events 6 lost
    assert(!probe_ev_fresh(&a, &b));
    b.oldest = 6;
    assert(probe_ev_fresh(&a, &b));
    strcpy(b.boot, "11111111"); // the Core restarted
    assert(!probe_ev_fresh(&a, &b));
    b.since = 4;
    strcpy(b.boot, a.boot);
    assert(!probe_ev_fresh(&a, &b));

    // Peer 192.168.4.2 is not 192.168.4.20, and port 8080 is not port 80.
    const char *drop[] = {"kind=drop", "if=lab", "peer=192.168.4.2:", "local=192.168.4.1:80"};
    assert(probe_ev_match(events1, 5, drop, 4, NULL) == 9);
    assert(probe_ev_match(events1, 9, drop, 4, NULL) == 0);
    const char *wrong[] = {"kind=wifi", "detail=wrong password 02:00:00:00:00:01"};
    assert(probe_ev_match(events1, 5, wrong, 2, NULL) == 11);
    assert(probe_ev_match(events1, 11, wrong, 2, NULL) == 0);
    const char *join[] = {"kind=wifi", "detail=join 02:00:00:00:00:01"};
    const char *line = NULL;
    char v[16];
    assert(probe_ev_match(events1, 5, join, 2, &line) == 6);
    probe_ev_value(line, "cipher", v, sizeof v);
    assert(!strcmp(v, "unknown"));
    probe_ev_value(line, "status", v, sizeof v);
    assert(!v[0]);
    assert(probe_ev_match(head1, 0, join, 2, NULL) == 0);

    assert(probe_isolation(200, "management-ap", true, true, false, false) == FAIL_CORE);
    assert(probe_isolation(-1, "", true, true, true, false) == PASS);
    assert(probe_isolation(-1, "", true, true, false, false) == INCONCLUSIVE);
    assert(probe_isolation(-1, "", false, true, true, false) == INCONCLUSIVE);
    assert(probe_isolation(-1, "", true, false, true, false) == INCONCLUSIVE);
    assert(probe_isolation(403, "", true, true, false, true) == PASS);
    assert(probe_isolation(200, "", true, true, true, false) == INCONCLUSIVE);
}

static void tls_event_checks(void)
{
    static const char ev[] =
        "boot=1 built=\"x\" uptime_ms=1 oldest=1 newest=9 since=3 count=5\n"
        "n=4 t=1 profile=wpa3 kind=tls-ok if=lab peer=192.168.4.2:1 local=192.168.4.1:8443 "
        "listener=8443 conn=7 client_cn=sticks3\n"
        "n=5 t=2 profile=wpa3 kind=tls-fail if=lab peer=192.168.4.2:2 local=192.168.4.1:8443 "
        "listener=8443 conn=8 code=-0x7480 reason=no-client-certificate\n"
        "n=6 t=3 profile=wpa3 kind=tls-ok if=lab peer=192.168.4.2:3 local=192.168.4.1:8443 "
        "listener=8443 conn=9 client_cn=sticks3\n"
        "n=7 t=4 profile=wpa3 kind=tls-ok if=lab peer=192.168.4.2:4 local=192.168.4.1:8443 "
        "listener=8443 conn=10 client_cn=other\n";
    assert(probe_tls_refusal(ev, 3, "peer=192.168.4.2:", "7", "9"));
    assert(!probe_tls_refusal(ev, 3, "peer=192.168.4.2:", "9", "7"));  // order
    assert(!probe_tls_refusal(ev, 3, "peer=192.168.4.3:", "7", "9"));  // another client
    assert(!probe_tls_refusal(ev, 3, "peer=192.168.4.2:", "7", "10")); // wrong client name
    assert(!probe_tls_refusal(ev, 3, "peer=192.168.4.2:", "", "9"));   // old Core: no tls_conn
    assert(!probe_tls_refusal(ev, 4, "peer=192.168.4.2:", "7", "9"));  // not fresh
}

static void clock_checks(void)
{
    assert(probe_uptime("ap\nuptime: 1 h 02 min 03 s\n") == 3723);
    assert(probe_uptime("unavailable") == -1);
    assert(probe_clock(100, 111, 9, 12) == PASS);
    assert(probe_clock(100, 3, 9, 12) == FAIL_CORE);
    assert(probe_clock(-1, 103, 9, 12) == INCONCLUSIVE);
    assert(probe_clock(1, 4, 2, 4) == INCONCLUSIVE);
}

static void radio_checks(void)
{
    lab_result_t join = {.got_ip = true};
    strcpy(join.ap_profile, "wpa2");
    strcpy(join.advertised, "WPA2");
    strcpy(join.auth, "WPA2");
    strcpy(join.cipher, "CCMP/CCMP");
    assert(probe_radio("wpa2", &join) == PASS);
    strcpy(join.cipher, "unknown/unknown");
    assert(probe_radio("wpa2", &join) == INCONCLUSIVE);
    strcpy(join.cipher, "TKIP/TKIP");
    assert(probe_radio("wpa2", &join) == FAIL_UNKNOWN);
    strcpy(join.ap_profile, "wpa3-compat");
    strcpy(join.advertised, "WPA2/WPA3");
    strcpy(join.auth, "WPA3-SAE");
    strcpy(join.cipher, "CCMP/CCMP");
    assert(probe_radio("wpa3-compat", &join) == INCONCLUSIVE);
}

int main(void)
{
    negative_joins();
    tls_checks();
    clock_checks();
    radio_checks();
    event_checks();
    tls_event_checks();
    puts("probe evidence: ok");
}
