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
    assert(probe_negative(&password, &join, true, false) == PASS);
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
    puts("probe evidence: ok");
}
