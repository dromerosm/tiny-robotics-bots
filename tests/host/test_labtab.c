// Host unit tests for the StickS3 lab client's profile table and result rows
// (sticks3/evo-03-lab-client/main/labtab.c). Run with scripts/test-host.sh.
// The source is included, so the script needs no entry.
#include <stdio.h>
#include "../../sticks3/evo-03-lab-client/main/labtab.c"

static int failures = 0;

#define CHECK(cond, msg)                                                                           \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            printf("  FAIL: %s (line %d)\n", msg, __LINE__);                                       \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

// The access point's keys, in its order (cores3-lite/evo-05-ap, GET /ap).
static const char *ap_keys[] = {"open",     "owe",      "wpa",       "wpa-wpa2",
                                "wpa2",     "wpa2-pmf", "wpa2-wpa3", "wpa3",
                                "wpa3-h2e", "wpa3-hnp", "wpa3-gcmp", "wpa3-compat"};

static void test_profiles(void)
{
    const int n = (int)(sizeof(ap_keys) / sizeof(ap_keys[0]));
    CHECK(lab_profile_count() == n, "one profile per AP profile");
    for (int i = 0; i < n; i++) {
        CHECK(lab_profile_find(ap_keys[i]) == i, ap_keys[i]);
    }
    CHECK(lab_profile_find("wep") == -1, "unknown key");
    CHECK(lab_profile_find(NULL) == -1, "NULL key");
    CHECK(lab_profile(-1) == NULL && lab_profile(n) == NULL, "out of range");
    CHECK(!lab_profile(0)->password && !lab_profile(1)->password, "open and OWE: no password");
    for (int i = 0; i < n; i++) {
        const lab_profile_t *p = lab_profile(i);
        if (p->min == LAB_MIN_WPA3 || p->min == LAB_MIN_OWE) {
            CHECK(p->pmf_required, "WPA3 and OWE need PMF");
        }
    }
    CHECK(lab_profile(lab_profile_find("wpa3-h2e"))->pwe == LAB_PWE_H2E, "H2E only");
    CHECK(lab_profile(lab_profile_find("wpa3-hnp"))->pwe == LAB_PWE_HNP, "H&P only");
    CHECK(lab_profile(lab_profile_find("wpa3-gcmp"))->pwe == LAB_PWE_H2E, "SAE-EXT needs H2E");
}

static void test_parse(void)
{
    char key[16];
    CHECK(lab_parse_ap_profile("profile: wpa3 (WPA3-SAE, PMF required)\nssid: x\n", key,
                               sizeof key) &&
              strcmp(key, "wpa3") == 0,
          "first line of GET /ap");
    CHECK(lab_parse_ap_profile("profile: wpa3-compat (WPA2 ...)\n", key, sizeof key) &&
              strcmp(key, "wpa3-compat") == 0,
          "a long key");
    CHECK(!lab_parse_ap_profile("ssid: cores3-lab\n", key, sizeof key), "no profile line");
    CHECK(!lab_parse_ap_profile("profile: wep (x)\n", key, sizeof key), "a key we do not know");
    CHECK(!lab_parse_ap_profile("profile: wpa3-compat (x)\n", key, 5), "too small a buffer");
    CHECK(!lab_parse_ap_profile(NULL, key, sizeof key), "NULL text");
}

static void test_me(void)
{
    char profile[16];
    int rssi = 1;
    CHECK(lab_parse_me("ip=192.168.4.2\nmac=1c:e4:cb:64:16:0c\nrssi=-23\nname=sticks3\n"
                       "connected_s=4\nnetwork=cores3-lab\nprofile=wpa3-gcmp\nchannel=1\n",
                       profile, sizeof profile, &rssi) &&
              strcmp(profile, "wpa3-gcmp") == 0 && rssi == -23,
          "GET :8080/me");
    CHECK(!lab_parse_me("ip=192.168.4.2\n", profile, sizeof profile, &rssi) && rssi == 0,
          "no profile, no rssi");
    CHECK(!lab_parse_me("profile=wpa3-compat\n", profile, 6, &rssi), "too small a buffer");
    CHECK(!lab_parse_me("xprofile=wpa3\n", profile, sizeof profile, &rssi),
          "a key only at the start of a line");
    CHECK(!lab_parse_me(NULL, profile, sizeof profile, &rssi), "NULL text");
}

static void test_results(void)
{
    lab_result_t r = {.profile = 8,
                      .done = true,
                      .joined = true,
                      .got_ip = true,
                      .reached = true,
                      .ap_set = 1,
                      .ip_ms = 1840,
                      .rssi = -41};
    strcpy(r.auth, "WPA3-SAE");
    CHECK(lab_passed(&r), "all steps passed");
    char row[64];
    lab_row(&r, row, sizeof row);
    CHECK(strstr(row, "wpa3") == row && strstr(row, " ok ") && strstr(row, "1840"), row);

    r.reached = false;
    CHECK(lab_passed(&r), "ping and the AP page are extras");
    r.got_ip = false;
    CHECK(!lab_passed(&r), "no address from DHCP is a fail");
    r.got_ip = true;
    r.ap_set = 0;
    CHECK(!lab_passed(&r), "the AP refused the profile");
    r.ap_set = -1;
    CHECK(lab_passed(&r), "an auto try does not switch the AP");
    strcpy(r.why, "AP runs another profile");
    CHECK(!lab_passed(&r), "a reason is a fail");
    r.why[0] = '\0';

    lab_result_t f = {.profile = LAB_AUTO, .done = true, .reason = 15};
    strcpy(f.why, lab_reason_name(f.reason));
    lab_row(&f, row, sizeof row);
    CHECK(strstr(row, "auto") == row && strstr(row, "FAIL") && strstr(row, "4-way"), row);
    CHECK(lab_reason_name(201) && lab_reason_name(211) && lab_reason_name(49) &&
              !lab_reason_name(99),
          "reason names");

    char small[8];
    lab_row(&r, small, sizeof small);
    CHECK(strlen(small) == sizeof(small) - 1, "a row is cut, not overflowed");
}

static void test_neg(void)
{
    CHECK(lab_neg_case_count() == 6, "six negative cases");
    for (int i = 0; i < lab_neg_case_count(); i++) {
        CHECK(lab_profile_find(lab_neg_case(i)->ap) >= 0, "a negative case names a real profile");
    }
    const lab_neg_case_t *bad = lab_neg_case(0), *compat = lab_neg_case(5);
    lab_result_t refused = {.done = true, .ap_set = 1, .reason = 15};
    strcpy(refused.why, "4-way timeout (password?)");
    CHECK(lab_neg_as_expected(bad, &refused), "a wrong password is refused");
    CHECK(!lab_neg_as_expected(compat, &refused), "compat should join");
    lab_result_t missing = refused;
    missing.reason = 201;
    CHECK(!lab_neg_as_expected(bad, &missing), "AP not found is no refusal");
    lab_result_t not_set = refused;
    not_set.ap_set = 0;
    CHECK(!lab_neg_as_expected(bad, &not_set), "the AP must run the case's profile");
    lab_result_t joined = {.done = true, .ap_set = 1, .joined = true, .got_ip = true};
    strcpy(joined.auth, "WPA2");
    CHECK(!lab_neg_as_expected(bad, &joined), "joining with a wrong password is BAD");
    CHECK(lab_neg_as_expected(compat, &joined), "compat joins as WPA2");
    strcpy(joined.auth, "WPA3-SAE");
    CHECK(!lab_neg_as_expected(compat, &joined), "compat with compat mode off is WPA2");
    char row[64];
    lab_neg_row(bad, &refused, row, sizeof row);
    CHECK(strstr(row, "ok refused 15") != NULL, "row says the reason");
}

static void test_tls(void)
{
    CHECK(lab_tls_case_count() == 4, "four TLS cases");
    const lab_tls_case_t *ca = lab_tls_case(0), *wrong = lab_tls_case(1);
    const lab_tls_case_t *cert = lab_tls_case(2), *nocert = lab_tls_case(3);
    lab_tls_result_t r = {.done = true, .connected = true, .ms = 1990};
    strcpy(r.transport, "https");
    CHECK(lab_tls_as_expected(ca, &r), "443 with the lab CA connects");
    CHECK(!lab_tls_as_expected(wrong, &r), "443 with a wrong CA must not connect");
    CHECK(!lab_tls_as_expected(cert, &r), "8443 must say mtls");
    strcpy(r.transport, "mtls");
    CHECK(!lab_tls_as_expected(cert, &r), "8443 without our name");
    strcpy(r.client_cn, "sticks3");
    CHECK(lab_tls_as_expected(cert, &r), "8443 with cn=sticks3");
    lab_tls_result_t refused = {.done = true, .err = -0x2700};
    CHECK(lab_tls_as_expected(wrong, &refused) && lab_tls_as_expected(nocert, &refused),
          "refused when it should be");
    CHECK(!lab_tls_as_expected(ca, &refused), "refused with the right CA is wrong");
    lab_tls_result_t none = {0};
    CHECK(!lab_tls_as_expected(nocert, &none), "not run yet");
    char row[64], cn[8];
    lab_tls_row(cert, &r, row, sizeof row);
    CHECK(strstr(row, "ok") && strstr(row, "cn=sticks3"), row);
    CHECK(
        lab_parse_value("ip=1\ntransport=mtls\nclient_cn=sticks3\n", "client_cn", cn, sizeof cn) &&
            strcmp(cn, "sticks3") == 0,
        "client_cn");
    CHECK(!lab_parse_value("client_cn=a-very-long-name\n", "client_cn", cn, sizeof cn), "too long");
}

static void test_table(void)
{
    lab_result_t rows[12] = {0};
    for (int i = 0; i < 12; i++) {
        rows[i].profile = i;
    }
    rows[4] = (lab_result_t){.profile = 4,
                             .done = true,
                             .joined = true,
                             .got_ip = true,
                             .reached = true,
                             .ap_set = 1,
                             .ip = 0x0204a8c0,
                             .rssi = -40};
    strcpy(rows[4].auth, "WPA2");
    rows[5] = (lab_result_t){.profile = 5, .done = true, .ap_set = 1};
    strcpy(rows[5].why, "AP not found");
    char html[8192];
    const size_t n = lab_table_html(rows, 12, html, sizeof html);
    CHECK(n == strlen(html), "length returned");
    CHECK(strstr(html, "<td>192.168.4.2</td>") != NULL, "address in dotted form");
    CHECK(strstr(html, "class=\"fail\">FAIL") && strstr(html, "AP not found"), "a failed row");
    CHECK(strstr(html, "</table>") != NULL, "the table ends");
    strcpy(rows[4].ap_profile, "wpa2");
    rows[4].ap_rssi = -30;
    lab_table_html(rows, 12, html, sizeof html);
    CHECK(strstr(html, "<td>wpa2, -30 dBm</td>") != NULL, "what the AP says");

    char tiny[100];
    const size_t m = lab_table_html(rows, 12, tiny, sizeof tiny);
    CHECK(m == sizeof(tiny) - 1 && strlen(tiny) == m, "a small buffer is cut, not overflowed");
}

int main(void)
{
    test_profiles();
    test_parse();
    test_me();
    test_tls();
    test_neg();
    test_results();
    test_table();
    if (failures) {
        printf("test_labtab: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_labtab: ok\n");
    return 0;
}
