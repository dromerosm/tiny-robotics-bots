#pragma once
#include "labtab.h"
#include <stdio.h>
#include <string.h>

typedef enum { INCONCLUSIVE, PASS, FAIL_CORE, FAIL_STICK, FAIL_UNKNOWN } verdict_t;

static inline verdict_t probe_negative(const lab_neg_case_t *c, const lab_result_t *r,
                                       bool controls, bool ap_refusal)
{
    if (!controls || !r->done)
        return INCONCLUSIVE;
    if (c->expect_join) {
        if (!r->got_ip || strcmp(r->ap_profile, c->ap))
            return INCONCLUSIVE;
        return !strcmp(r->auth, c->auth) ? PASS : FAIL_UNKNOWN;
    }
    if (r->got_ip && !strcmp(r->ap_profile, c->ap))
        return FAIL_UNKNOWN; // An existing security association could have been reused.
    if (r->joined || r->got_ip)
        return INCONCLUSIVE;
    if (c->wrong_password && (r->reason == 202 || (r->reason == 15 && ap_refusal)))
        return PASS;
    // 210 means the station filtered the beacon. No AP refusal was observed.
    return INCONCLUSIVE;
}

static inline verdict_t probe_trust(const lab_tls_result_t *r, bool controls, bool wrong_ca,
                                    bool untrusted)
{
    if (!controls || !r->done)
        return INCONCLUSIVE;
    if (wrong_ca) {
        if (r->connected)
            return FAIL_STICK;
        return untrusted ? PASS : INCONCLUSIVE;
    }
    if (r->http_status == 200 && !strcmp(r->transport, "mtls"))
        return FAIL_CORE;
    // The AP supplies no correlated client-certificate rejection reason.
    return INCONCLUSIVE;
}

static inline long probe_uptime(const char *text)
{
    const char *line = strstr(text, "\nuptime: ");
    long h, m, s;
    if (!line || sscanf(line, " uptime: %ld h %ld min %ld s", &h, &m, &s) != 3 || h < 0 ||
        h > 500000 || m < 0 || m >= 60 || s < 0 || s >= 60)
        return -1;
    return h * 3600 + m * 60 + s;
}

static inline verdict_t probe_radio(const char *key, const lab_result_t *r)
{
    static const struct {
        const char *profile, *beacon, *link, *cipher;
    } expected[] = {
        {"open", "open", "open", "none/none"},
        {"owe", "OWE", "OWE", "CCMP/CCMP"},
        {"wpa", "WPA", "WPA", "TKIP/TKIP"},
        {"wpa-wpa2", "WPA/WPA2", "WPA2", "CCMP/TKIP"},
        {"wpa2", "WPA2", "WPA2", "CCMP/CCMP"},
        {"wpa2-pmf", "WPA2", "WPA2", "CCMP/CCMP"},
        {"wpa2-wpa3", "WPA2/WPA3", "WPA3-SAE", "CCMP/CCMP"},
        {"wpa3", "WPA3-SAE", "WPA3-SAE", "CCMP/CCMP"},
        {"wpa3-h2e", "WPA3-SAE", "WPA3-SAE", "CCMP/CCMP"},
        {"wpa3-hnp", "WPA3-SAE", "WPA3-SAE", "CCMP/CCMP"},
        {"wpa3-gcmp", "WPA3-SAE", "WPA3-SAE", "GCMP-256/GCMP-256"},
        {"wpa3-compat", "WPA2", "WPA3-SAE", "CCMP/CCMP"},
    };
    if (!r->got_ip || strcmp(r->ap_profile, key) || !r->advertised[0] ||
        !strcmp(r->advertised, "unseen") || !strcmp(r->advertised, "other") || !r->cipher[0] ||
        strstr(r->cipher, "unknown") || !r->auth[0] || !strcmp(r->auth, "other"))
        return INCONCLUSIVE;
    for (size_t i = 0; i < sizeof expected / sizeof expected[0]; i++) {
        if (strcmp(key, expected[i].profile))
            continue;
        bool beacon = !strcmp(r->advertised, expected[i].beacon);
        // A compatibility-aware station may report the SAE side of this profile.
        if (!strcmp(key, "wpa3-compat") && !strcmp(r->advertised, "WPA2/WPA3")) {
            // The scan reports a broad auth mode. It cannot identify the compatibility element.
            return INCONCLUSIVE;
        }
        return beacon && !strcmp(r->auth, expected[i].link) &&
                       !strcmp(r->cipher, expected[i].cipher)
                   ? PASS
                   : FAIL_UNKNOWN;
    }
    return INCONCLUSIVE;
}

static inline verdict_t probe_clock(long before, long after, long min_elapsed, long max_elapsed)
{
    if (before < 0 || after < 0)
        return INCONCLUSIVE;
    long delta = after - before;
    if (delta < min_elapsed)
        return FAIL_CORE;
    return delta <= max_elapsed && before > max_elapsed + 1 ? PASS : INCONCLUSIVE;
}
