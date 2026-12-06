// The lab profiles and the result rows. See labtab.h.
#include "labtab.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// The same keys and order as the access point (cores3-lite/evo-05-ap,
// main/ap.c). For each one the stick asks for exactly that security, so a
// pass means it really used it: WPA3 profiles with PMF required, the PWE of
// the profile, OWE with owe_enabled.
static const lab_profile_t profiles[] = {
    {"open", "Open", false, LAB_MIN_OPEN, false, LAB_PWE_BOTH},
    {"owe", "OWE", false, LAB_MIN_OWE, true, LAB_PWE_BOTH},
    {"wpa", "WPA TKIP", true, LAB_MIN_WPA, false, LAB_PWE_BOTH},
    {"wpa-wpa2", "WPA/WPA2", true, LAB_MIN_WPA, false, LAB_PWE_BOTH},
    {"wpa2", "WPA2", true, LAB_MIN_WPA2, false, LAB_PWE_BOTH},
    {"wpa2-pmf", "WPA2+PMF", true, LAB_MIN_WPA2, true, LAB_PWE_BOTH},
    {"wpa2-wpa3", "WPA2/WPA3", true, LAB_MIN_WPA2, false, LAB_PWE_BOTH},
    {"wpa3", "WPA3", true, LAB_MIN_WPA3, true, LAB_PWE_BOTH},
    {"wpa3-h2e", "WPA3 H2E", true, LAB_MIN_WPA3, true, LAB_PWE_H2E},
    {"wpa3-hnp", "WPA3 H&P", true, LAB_MIN_WPA3, true, LAB_PWE_HNP},
    {"wpa3-gcmp", "WPA3 GCMP", true, LAB_MIN_WPA3, true, LAB_PWE_H2E},
    {"wpa3-compat", "WPA3 compat", true, LAB_MIN_WPA2, false, LAB_PWE_BOTH},
};
#define N_PROFILES ((int)(sizeof(profiles) / sizeof(profiles[0])))

int lab_profile_count(void)
{
    return N_PROFILES;
}

const lab_profile_t *lab_profile(int index)
{
    return index >= 0 && index < N_PROFILES ? &profiles[index] : NULL;
}

int lab_profile_find(const char *key)
{
    for (int i = 0; key && i < N_PROFILES; i++) {
        if (strcmp(profiles[i].key, key) == 0) {
            return i;
        }
    }
    return -1;
}

const char *lab_pwe_name(lab_pwe_t pwe)
{
    return pwe == LAB_PWE_H2E ? "H2E" : pwe == LAB_PWE_HNP ? "H&P" : "both";
}

bool lab_passed(const lab_result_t *r)
{
    return r->done && r->joined && r->got_ip && r->ap_set != 0 && !r->why[0];
}

// The numbers are ESP-IDF's wifi_err_reason_t (esp_wifi_types_generic.h).
const char *lab_reason_name(int reason)
{
    switch (reason) {
        case 2:
            return "auth expired";
        case 3:
            return "deauth by the AP";
        case 8:
            return "left";
        case 14:
            return "MIC failure";
        case 15:
            return "4-way timeout (password?)";
        case 18:
            return "group cipher refused";
        case 19:
            return "pairwise cipher refused";
        case 20:
            return "AKM refused";
        case 22:
            return "RSN caps refused";
        case 24:
        case 29:
            return "cipher or AKM refused";
        case 49:
            return "old PMKID (SAE cache)";
        case 200:
            return "beacon timeout";
        case 201:
            return "AP not found";
        case 202:
            return "auth failed";
        case 203:
            return "assoc failed";
        case 204:
            return "handshake timeout";
        case 205:
            return "connection failed";
        case 209:
            return "SA query timeout (PMF)";
        case 210:
            return "no AP with this security";
        case 211:
            return "AP below auth threshold";
        default:
            return NULL;
    }
}

bool lab_parse_ap_profile(const char *text, char *key, size_t size)
{
    static const char head[] = "profile: ";
    if (!text || strncmp(text, head, sizeof(head) - 1) != 0 || size == 0) {
        return false;
    }
    const char *p = text + sizeof(head) - 1;
    const size_t n = strcspn(p, " \n(");
    if (n == 0 || n >= size) {
        return false;
    }
    memcpy(key, p, n);
    key[n] = '\0';
    return lab_profile_find(key) >= 0;
}

// The value of "key=" at the start of a line, up to the newline.
static const char *value_of(const char *text, const char *key, size_t *len)
{
    const size_t k = strlen(key);
    for (const char *line = text; line && *line;) {
        if (strncmp(line, key, k) == 0 && line[k] == '=') {
            *len = strcspn(line + k + 1, "\r\n");
            return line + k + 1;
        }
        line = strchr(line, '\n');
        line = line ? line + 1 : NULL;
    }
    return NULL;
}

static const lab_tls_case_t tls_cases[] = {
    {"443 lab CA", 443, "https", false, false, true},
    {"443 wrong CA", 443, "https", true, false, false},
    {"8443 cert", 8443, "mtls", false, true, true},
    {"8443 no cert", 8443, "mtls", false, false, false},
};

int lab_tls_case_count(void)
{
    return (int)(sizeof(tls_cases) / sizeof(tls_cases[0]));
}

const lab_tls_case_t *lab_tls_case(int index)
{
    return index >= 0 && index < lab_tls_case_count() ? &tls_cases[index] : NULL;
}

bool lab_tls_as_expected(const lab_tls_case_t *c, const lab_tls_result_t *r)
{
    if (!r->done) {
        return false;
    }
    if (!c->expect_ok) {
        return !r->connected;
    }
    return r->connected && strcmp(r->transport, c->transport) == 0 &&
           (!c->client_cert || strcmp(r->client_cn, "sticks3") == 0);
}

static const lab_neg_case_t neg_cases[] = {
    {"wpa2 bad pass", "wpa2", true, LAB_MIN_WPA2, LAB_PWE_BOTH, false, false, NULL},
    {"mixed bad pass", "wpa2-wpa3", true, LAB_MIN_WPA2, LAB_PWE_BOTH, false, false, NULL},
    {"wpa3 bad pass", "wpa3", true, LAB_MIN_WPA3, LAB_PWE_BOTH, false, false, NULL},
    {"h2e to h&p AP", "wpa3-hnp", false, LAB_MIN_WPA3, LAB_PWE_H2E, false, false, NULL},
    {"h&p to h2e AP", "wpa3-h2e", false, LAB_MIN_WPA3, LAB_PWE_HNP, false, false, NULL},
    {"compat as wpa2", "wpa3-compat", false, LAB_MIN_WPA2, LAB_PWE_BOTH, true, true, "WPA2"},
};

int lab_neg_case_count(void)
{
    return (int)(sizeof(neg_cases) / sizeof(neg_cases[0]));
}

const lab_neg_case_t *lab_neg_case(int index)
{
    return index >= 0 && index < lab_neg_case_count() ? &neg_cases[index] : NULL;
}

bool lab_neg_as_expected(const lab_neg_case_t *c, const lab_result_t *r)
{
    if (!r->done || r->ap_set != 1) {
        return false;
    }
    if (c->expect_join) {
        return lab_passed(r) && (!c->auth || strcmp(r->auth, c->auth) == 0);
    }
    // A refusal from the radio, not a missing access point.
    return !r->joined && !r->got_ip && r->reason != 0 && r->reason != 201;
}

void lab_neg_row(const lab_neg_case_t *c, const lab_result_t *r, char *out, size_t size)
{
    const bool ok = lab_neg_as_expected(c, r);
    if (!r->done) {
        snprintf(out, size, "%-14s -", c->name);
    } else if (r->joined) {
        snprintf(out, size, "%-14s %s joined %s", c->name, ok ? "ok" : "BAD", r->auth);
    } else {
        snprintf(out, size, "%-14s %s refused %d", c->name, ok ? "ok" : "BAD", r->reason);
    }
}

bool lab_parse_value(const char *text, const char *key, char *out, size_t size)
{
    size_t n = 0;
    const char *v = text ? value_of(text, key, &n) : NULL;
    if (!v || n >= size) {
        return false;
    }
    memcpy(out, v, n);
    out[n] = '\0';
    return true;
}

void lab_tls_row(const lab_tls_case_t *c, const lab_tls_result_t *r, char *out, size_t size)
{
    const bool ok = lab_tls_as_expected(c, r);
    if (!r->done) {
        snprintf(out, size, "%-12s -", c->name);
    } else if (r->connected) {
        snprintf(out, size, "%-12s %s %u ms%s%s", c->name, ok ? "ok" : "BAD", (unsigned)r->ms,
                 r->client_cn[0] ? " cn=" : "", r->client_cn);
    } else {
        snprintf(out, size, "%-12s %s refused %u ms", c->name, ok ? "ok" : "BAD", (unsigned)r->ms);
    }
}

bool lab_parse_me(const char *text, char *profile, size_t size, int *rssi)
{
    size_t n = 0;
    const char *v = text ? value_of(text, "rssi", &n) : NULL;
    *rssi = v ? atoi(v) : 0;
    v = text ? value_of(text, "profile", &n) : NULL;
    if (!v || n == 0 || n >= size) {
        return false;
    }
    memcpy(profile, v, n);
    profile[n] = '\0';
    return true;
}

static const char *name_of(const lab_result_t *r)
{
    const lab_profile_t *p = lab_profile(r->profile);
    return p ? p->key : "auto";
}

void lab_row(const lab_result_t *r, char *out, size_t size)
{
    if (!r->done) {
        snprintf(out, size, "%-11s -", name_of(r));
    } else if (lab_passed(r)) {
        snprintf(out, size, "%-11s ok %4u ms %d dBm %s", name_of(r), (unsigned)r->ip_ms, r->rssi,
                 r->auth);
    } else {
        snprintf(out, size, "%-11s FAIL %s", name_of(r), r->why[0] ? r->why : "?");
    }
}

#define PUT(...)                                                                                   \
    do {                                                                                           \
        if (at < size) {                                                                           \
            const int w = snprintf(out + at, size - at, __VA_ARGS__);                              \
            at += w > 0 ? (size_t)w : 0;                                                           \
        }                                                                                          \
    } while (0)

size_t lab_table_html(const lab_result_t *rows, int n, char *out, size_t size)
{
    size_t at = 0;
    if (size == 0) {
        return 0;
    }
    out[0] = '\0';
    PUT("<table><tr><th>Profile</th><th>Result</th><th>Auth</th><th>Cipher</th>"
        "<th>PMF</th><th>PWE</th><th>Join</th><th>IP</th><th>RSSI</th><th>Address</th>"
        "<th>Ping</th><th>AP says</th><th>Why</th></tr>\n");
    for (int i = 0; i < n; i++) {
        const lab_result_t *r = &rows[i];
        const lab_profile_t *p = lab_profile(r->profile);
        const bool ok = lab_passed(r);
        PUT("<tr><td>%s</td><td class=\"%s\">%s</td>", name_of(r),
            !r->done ? ""
            : ok     ? "ok"
                     : "fail",
            !r->done ? "-"
            : ok     ? "pass"
                     : "FAIL");
        if (r->done && r->joined) {
            char again[40] = "";
            if (r->tries > 1) {
                const char *first = lab_reason_name(r->first_reason);
                snprintf(again, sizeof again, ", 2nd try (1st: %s)", first ? first : "?");
            }
            PUT("<td>%s</td><td>%s</td><td>%s</td><td>%s</td><td>%u ms%s</td>", r->auth, r->cipher,
                p ? (p->pmf_required ? "required" : "optional") : "?",
                p && p->min == LAB_MIN_WPA3 ? lab_pwe_name(p->pwe) : "-", (unsigned)r->join_ms,
                again);
        } else {
            PUT("<td></td><td></td><td></td><td></td><td></td>");
        }
        if (r->got_ip) {
            const uint8_t *b = (const uint8_t *)&r->ip;
            PUT("<td>%u ms</td><td>%d dBm</td><td>%u.%u.%u.%u</td>", (unsigned)r->ip_ms, r->rssi,
                b[0], b[1], b[2], b[3]);
        } else {
            PUT("<td></td><td></td><td></td>");
        }
        if (r->got_ip) {
            PUT("<td>%d/5</td>", r->pings);
        } else {
            PUT("<td></td>");
        }
        if (r->ap_profile[0]) {
            PUT("<td>%s, %d dBm</td>", r->ap_profile, r->ap_rssi);
        } else {
            PUT("<td></td>");
        }
        PUT("<td>%s</td></tr>\n", r->why);
    }
    PUT("</table>\n");
    if (at >= size) {
        out[size - 1] = '\0';
        return size - 1;
    }
    return at;
}
