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
    // 202 and 15 are only what the Stick saw. A pass needs the Core's fresh wrong-password event.
    if (c->wrong_password && (r->reason == 202 || r->reason == 15))
        return ap_refusal ? PASS : INCONCLUSIVE;
    // 210 means the station filtered the beacon. No AP refusal was observed.
    return INCONCLUSIVE;
}

// evidence: for a wrong CA, the Stick's own verify error; without a client certificate, the
// Core's tls-fail event for this connection between the two controls (probe_tls_refusal).
static inline verdict_t probe_trust(const lab_tls_result_t *r, bool controls, bool wrong_ca,
                                    bool evidence)
{
    if (!controls || !r->done)
        return INCONCLUSIVE;
    if (wrong_ca) {
        if (r->connected)
            return FAIL_STICK;
        return evidence ? PASS : INCONCLUSIVE;
    }
    if (r->http_status == 200 && !strcmp(r->transport, "mtls"))
        return FAIL_CORE;
    return evidence && r->http_status != 200 ? PASS : INCONCLUSIVE;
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

// The CoreS3 Lite's numbered event history (GET /ap/events?since=N, evo-05-ap README).
typedef struct {
    bool ok;
    char boot[12];
    unsigned long uptime_ms, oldest, newest, since;
    int count;
} probe_ev_head_t;

static inline bool probe_ev_head(const char *text, probe_ev_head_t *h)
{
    memset(h, 0, sizeof *h);
    const char *up = text ? strstr(text, " uptime_ms=") : NULL;
    const char *nl = text ? strchr(text, '\n') : NULL;
    h->ok = text && !strncmp(text, "boot=", 5) && up && (!nl || up < nl) &&
            sscanf(text, "boot=%11s", h->boot) == 1 &&
            sscanf(up, " uptime_ms=%lu oldest=%lu newest=%lu since=%lu count=%d", &h->uptime_ms,
                   &h->oldest, &h->newest, &h->since, &h->count) == 5;
    return h->ok;
}

// The second read covers everything after the first: same boot, and nothing lost in between.
static inline bool probe_ev_fresh(const probe_ev_head_t *before, const probe_ev_head_t *after)
{
    return before->ok && after->ok && !strcmp(before->boot, after->boot) &&
           after->since == before->newest && after->oldest <= after->since + 1 &&
           after->newest >= before->newest;
}

// A token matches a whole field. One that ends in ':' matches an address with any port.
static inline bool probe_ev_has(const char *line, const char *end, const char *token)
{
    size_t n = strlen(token);
    for (const char *p = line; p + n <= end; p++) {
        if ((p == line || p[-1] == ' ') && !strncmp(p, token, n) &&
            (token[n - 1] == ':' || p + n == end || p[n] == ' '))
            return true;
    }
    return false;
}

// The number of the first event after `after` that has every token, or 0. *found is its line.
static inline unsigned long probe_ev_match(const char *text, unsigned long after,
                                           const char *const *want, int count, const char **found)
{
    for (const char *line = text ? strchr(text, '\n') : NULL; line && line[1];
         line = strchr(line, '\n')) {
        line++;
        const char *end = strchr(line, '\n');
        if (!end)
            end = line + strlen(line);
        unsigned long n;
        if (sscanf(line, "n=%lu ", &n) != 1 || n <= after)
            continue;
        int i = 0;
        while (i < count && probe_ev_has(line, end, want[i]))
            i++;
        if (i == count) {
            if (found)
                *found = line;
            return n;
        }
    }
    return 0;
}

// The value of " key=" in one event line (up to the next space), or "" if absent.
static inline void probe_ev_value(const char *line, const char *key, char *out, size_t size)
{
    char field[24];
    out[0] = 0;
    if (!line)
        return;
    const char *end = strchr(line, '\n');
    if (!end)
        end = line + strlen(line);
    snprintf(field, sizeof field, " %s=", key);
    const char *p = strstr(line, field);
    if (!p || p >= end)
        return;
    p += strlen(field);
    size_t n = strcspn(p, " \n");
    if (n >= size)
        n = size - 1;
    memcpy(out, p, n);
    out[n] = 0;
}

// Management exposure from the lab (handoff table). Access needs the management handler's
// identity on the lab response. A block needs both controls, a complete event read, and a
// fresh drop (no answer) or deny (403) for this request.
static inline verdict_t probe_isolation(int lab_status, const char *lab_resource, bool controls,
                                        bool fresh, bool dropped, bool denied)
{
    if (lab_resource && !strcmp(lab_resource, "management-ap"))
        return FAIL_CORE;
    if (!controls || !fresh)
        return INCONCLUSIVE;
    return (lab_status < 0 && dropped) || (lab_status == 403 && denied) ? PASS : INCONCLUSIVE;
}

// 8443 without a client certificate, bracketed by two certificate controls. Both controls must
// match their own tls-ok event (conn, client_cn=sticks3), and the refusal must fall between them.
static inline bool probe_tls_refusal(const char *events, unsigned long after, const char *peer,
                                     const char *conn_a, const char *conn_b)
{
    char ca[24], cb[24];
    if (!conn_a[0] || !conn_b[0] || !strcmp(conn_a, conn_b))
        return false;
    snprintf(ca, sizeof ca, "conn=%s", conn_a);
    snprintf(cb, sizeof cb, "conn=%s", conn_b);
    const char *ok_a[] = {"kind=tls-ok", peer, "listener=8443", ca, "client_cn=sticks3"};
    const char *ok_b[] = {"kind=tls-ok", peer, "listener=8443", cb, "client_cn=sticks3"};
    const char *fail[] = {"kind=tls-fail", peer, "listener=8443", "reason=no-client-certificate"};
    unsigned long a = probe_ev_match(events, after, ok_a, 5, NULL);
    unsigned long b = probe_ev_match(events, after, ok_b, 5, NULL);
    unsigned long f = a ? probe_ev_match(events, a, fail, 4, NULL) : 0;
    return a && b && f && a < f && f < b;
}
