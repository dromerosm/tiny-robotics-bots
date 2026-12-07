// Fixed checks for the CoreS3 Lite lab. Only the worker changes the AP profile.
#include "probe_io.h"
#include "probe_rules.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "tr_ota.h"
#include <stdarg.h>
#include <stdlib.h>
#if LAB_TLS
#include "mbedtls/x509.h"
#endif

#define REPORT_SIZE 12288
static char report[REPORT_SIZE], latest[160];
static size_t used;
static unsigned counts[5];
static portMUX_TYPE guard = portMUX_INITIALIZER_UNLOCKED;
static const char *const names[] = {"INCONCLUSIVE", "PASS", "FAIL/Core", "FAIL/Stick",
                                    "FAIL/unknown"};

static void record(verdict_t v, const char *test, const char *fmt, ...)
{
    char detail[180], line[240];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(detail, sizeof detail, fmt, ap);
    va_end(ap);
    snprintf(line, sizeof line, "%s | %s | %s", names[v], test, detail);
    portENTER_CRITICAL(&guard);
    counts[v]++;
    strlcpy(latest, line, sizeof latest);
    if (used + strlen(line) + 2 < sizeof report) {
        strcpy(report + used, line);
        used += strlen(line);
        report[used++] = '\n';
        report[used] = 0;
    }
    portEXIT_CRITICAL(&guard);
}

// A negative index shows the most recent result. Past the last row, wrap to the first.
int probe_status(int index, char *out, size_t size)
{
    portENTER_CRITICAL(&guard);
    const char *row = report;
    if (index < 0 && latest[0]) {
        strlcpy(out, latest, size);
    } else {
        for (int i = 0; i < index; i++) {
            const char *end = strchr(row, '\n');
            if (!end || !end[1]) {
                index = 0;
                row = report;
                break;
            }
            row = end + 1;
        }
        size_t n = strcspn(row, "\n");
        if (n >= size)
            n = size - 1;
        memcpy(out, row, n);
        out[n] = 0;
    }
    portEXIT_CRITICAL(&guard);
    return index;
}

esp_err_t probe_page(httpd_req_t *req)
{
    char *copy = malloc(REPORT_SIZE);
    if (!copy)
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no memory");
    portENTER_CRITICAL(&guard);
    memcpy(copy, report, used + 1);
    portEXIT_CRITICAL(&guard);
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t err = httpd_resp_sendstr(req, copy[0] ? copy : "No results yet.\n");
    free(copy);
    return err;
}

static int management(const char *resource, char *out, size_t size)
{
    char url[128];
    snprintf(url, sizeof url, "http://%s/%s", lab_ap_host(), resource);
    return lab_wait_home() ? lab_http(HTTP_METHOD_GET, url, false, out, size) : -1;
}

typedef struct {
    long uptime;
    int64_t start, end;
} clock_sample_t;

static clock_sample_t sample(void)
{
    char text[320];
    clock_sample_t s = {.start = esp_timer_get_time()};
    s.uptime = management("", text, sizeof text) == 200 ? probe_uptime(text) : -1;
    s.end = esp_timer_get_time();
    return s;
}

static void continuity(const char *block, clock_sample_t a, clock_sample_t b)
{
    long lo = (b.start - a.end) / 1000000 - 1;
    long hi = (b.end - a.start) / 1000000 + 1;
    verdict_t v = probe_clock(a.uptime, b.uptime, lo, hi);
    record(v, "Core uptime", "%s: %ld -> %ld s", block, a.uptime, b.uptime);
}

static verdict_t select_profile(const char *key)
{
    char observed[20] = "";
    if (!lab_wait_home() || !lab_set_profile(key))
        return INCONCLUSIVE;
    vTaskDelay(pdMS_TO_TICKS(1600));
    if (!lab_read_profile(observed, sizeof observed))
        return INCONCLUSIVE;
    return !strcmp(observed, key) ? PASS : FAIL_CORE;
}

static bool valid_link(const lab_result_t *r, const char *key)
{
    return r->joined && r->got_ip && r->me_status == 200 && !strcmp(r->ap_profile, key);
}

// The Core's event history, read from home. events() keeps the body in ev_text for matching.
#define EV_SIZE 6144
static char *ev_text;

static bool events(unsigned long since, probe_ev_head_t *h)
{
    char url[96];
    memset(h, 0, sizeof *h);
    if (!ev_text && !(ev_text = malloc(EV_SIZE)))
        return false;
    ev_text[0] = 0;
    snprintf(url, sizeof url, "http://%s/ap/events?since=%lu", lab_ap_host(), since);
    return lab_wait_home() && lab_http(HTTP_METHOD_GET, url, false, ev_text, EV_SIZE) == 200 &&
           probe_ev_head(ev_text, h);
}

static void station_mac(char *out, size_t size)
{
    uint8_t mac[6];
    out[0] = 0;
    if (esp_wifi_get_mac(WIFI_IF_STA, mac) == ESP_OK)
        snprintf(out, size, "%02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4],
                 mac[5]);
}

static void peer_token(uint32_t ip, char *out, size_t size)
{
    const unsigned char *b = (const unsigned char *)&ip;
    snprintf(out, size, "peer=%u.%u.%u.%u:", b[0], b[1], b[2], b[3]);
}

// Lab side of the isolation check: a public control, then the management page.
static int lab_me_status, isolation_status;
static lab_http_id_t lab_me_id, isolation_id;
static void check_lab_side(void)
{
    char body[160];
    lab_me_status = lab_http_id(HTTP_METHOD_GET, "http://192.168.4.1:8080/me", false, body,
                                sizeof body, &lab_me_id);
    isolation_status = lab_http_id(HTTP_METHOD_GET, "http://192.168.4.1/ap", false, body,
                                   sizeof body, &isolation_id);
}

static void profile_cases(void)
{
    char mac[18];
    station_mac(mac, sizeof mac);
    for (int i = 0; i < lab_profile_count(); i++) {
        const char *key = lab_profile(i)->key;
        lab_result_t r = {.profile = i};
        verdict_t selected = select_profile(key);
        if (selected != PASS) {
            record(selected, key, "management readback did not confirm requested profile");
            continue;
        }
        probe_ev_head_t before, after;
        bool baseline = events(0, &before);
        lab_me_status = isolation_status = 0;
        memset(&lab_me_id, 0, sizeof lab_me_id);
        memset(&isolation_id, 0, sizeof isolation_id);
        probe_join(&r, NULL, check_lab_side);
        bool valid = valid_link(&r, key);
        verdict_t link = valid ? PASS : INCONCLUSIVE;
        if (r.ap_profile[0] && strcmp(r.ap_profile, key))
            link = FAIL_CORE;
        if (r.me_status >= 500)
            link = FAIL_CORE;
        if (!strcmp(r.why, "station config failed"))
            link = FAIL_STICK;
        record(link, key, "assoc=%d DHCP=%d /me=%d profile=%s tries=%d first=%d final=%d", r.joined,
               r.got_ip, r.me_status, r.ap_profile, r.tries, r.first_reason, r.reason);

        // Home control: the management page, identified by its handler.
        char body[1800], current[20] = "";
        lab_http_id_t home_id = {0};
        char url[96];
        snprintf(url, sizeof url, "http://%s/ap", lab_ap_host());
        int home_status =
            lab_wait_home() ? lab_http_id(HTTP_METHOD_GET, url, false, body, sizeof body, &home_id)
                            : -1;
        bool home = home_status == 200 && !strcmp(home_id.resource, "management-ap") &&
                    lab_parse_ap_profile(body, current, sizeof current) && !strcmp(current, key);
        bool read = baseline && events(before.newest, &after);
        bool fresh = read && probe_ev_fresh(&before, &after);

        // The Core's view of the join. Its AP driver reports these fields as unknown.
        char join[40], core_auth[16] = "", core_cipher[16] = "", core_sa[16] = "";
        const char *line = NULL;
        snprintf(join, sizeof join, "detail=join %s", mac);
        const char *want_join[] = {"kind=wifi", join};
        if (read && probe_ev_match(ev_text, before.newest, want_join, 2, &line)) {
            probe_ev_value(line, "auth", core_auth, sizeof core_auth);
            probe_ev_value(line, "cipher", core_cipher, sizeof core_cipher);
            probe_ev_value(line, "sa", core_sa, sizeof core_sa);
        }
        verdict_t radio = probe_radio(key, &r);
        record(radio, "profile observation",
               "%s advertised=%s associated=%s cipher=%s | Core auth=%s cipher=%s sa=%s", key,
               r.advertised, r.auth, r.cipher, core_auth[0] ? core_auth : "-",
               core_cipher[0] ? core_cipher : "-", core_sa[0] ? core_sa : "-");

        char peer[32];
        peer_token(r.ip, peer, sizeof peer);
        const char *want_drop[] = {"kind=drop", "if=lab", peer, "local=192.168.4.1:80"};
        const char *want_deny[] = {"kind=deny", "if=lab", peer, "local=192.168.4.1:80"};
        unsigned long drop =
            fresh && r.got_ip ? probe_ev_match(ev_text, before.newest, want_drop, 4, NULL) : 0;
        unsigned long deny =
            fresh && r.got_ip ? probe_ev_match(ev_text, before.newest, want_deny, 4, NULL) : 0;
        bool lab_control = valid && lab_me_status == 200 && !strcmp(lab_me_id.resource, "lab-me");
        verdict_t v = probe_isolation(isolation_status, isolation_id.resource, lab_control && home,
                                      fresh, drop, deny);
        record(v, "lab isolation",
               "%s lab /me=%d %s | lab /ap=%d %s | home /ap=%d %s | boot=%s since=%lu drop=%lu "
               "deny=%lu%s",
               key, lab_me_status, lab_me_id.resource[0] ? lab_me_id.resource : "-",
               isolation_status, isolation_id.resource[0] ? isolation_id.resource : "-",
               home_status, home_id.resource[0] ? home_id.resource : "-",
               before.ok ? before.boot : "-", before.newest, drop, deny,
               !read    ? " (no event read)"
               : !fresh ? " (boot or gap)"
                        : "");
    }
}

// A new wrong-password event for this station, numbered after `since`.
static bool refusal_event(const probe_ev_head_t *before)
{
    char mac[18], detail[48];
    probe_ev_head_t after;
    station_mac(mac, sizeof mac);
    snprintf(detail, sizeof detail, "detail=wrong password %s", mac);
    const char *want[] = {"kind=wifi", detail};
    return mac[0] && before->ok && events(before->newest, &after) &&
           probe_ev_fresh(before, &after) &&
           probe_ev_match(ev_text, before->newest, want, 2, NULL) > 0;
}

static void negative_cases(void)
{
    for (int i = 0; i < lab_neg_case_count(); i++) {
        const lab_neg_case_t *c = lab_neg_case(i);
        lab_result_t a = {.profile = lab_profile_find(c->ap)}, r = a, b = a;
        if (select_profile(c->ap) != PASS) {
            record(INCONCLUSIVE, c->name, "management profile unavailable");
            continue;
        }
        probe_join(&a, NULL, NULL);
        probe_ev_head_t before = {0};
        if (c->wrong_password)
            events(0, &before);
        if (lab_wait_home() && valid_link(&a, c->ap))
            probe_join(&r, c, NULL);
        bool refused = c->wrong_password && r.done && refusal_event(&before);
        if (lab_wait_home())
            probe_join(&b, NULL, NULL);
        bool controls = valid_link(&a, c->ap) && valid_link(&b, c->ap);
        record(probe_negative(c, &r, controls, refused), c->name,
               "controls=%d/%d joined=%d DHCP=%d auth=%s reason=%d AP-refusal=%d%s",
               valid_link(&a, c->ap), valid_link(&b, c->ap), r.joined, r.got_ip, r.auth, r.reason,
               refused, r.reason == 210 ? " (Stick filtered beacon)" : "");
    }
}

#if LAB_TLS
static bool tls_control(const lab_tls_case_t *c, const lab_tls_result_t *r)
{
    return r->http_status == 200 && lab_tls_as_expected(c, r);
}

// Runs on the lab network. The Core's events are read from home afterwards.
static lab_tls_result_t tls[2][3];
static void tls_requests(void)
{
    for (int p = 0; p < 2; p++) {
        const lab_tls_case_t *good = lab_tls_case(2 * p), *bad = lab_tls_case(2 * p + 1);
        lab_tls_request(good, &tls[p][0]);
        lab_tls_request(bad, &tls[p][1]);
        lab_tls_request(good, &tls[p][2]);
    }
}

static void tls_checks(uint32_t ip, const probe_ev_head_t *before)
{
    probe_ev_head_t after;
    bool fresh = before->ok && events(before->newest, &after) && probe_ev_fresh(before, &after);
    char peer[32];
    peer_token(ip, peer, sizeof peer);
    for (int p = 0; p < 2; p++) {
        const lab_tls_case_t *good = lab_tls_case(2 * p), *bad = lab_tls_case(2 * p + 1);
        const lab_tls_result_t *a = &tls[p][0], *r = &tls[p][1], *b = &tls[p][2];
        bool before_ok = tls_control(good, a), after_ok = tls_control(good, b);
        record(before_ok && after_ok ? PASS : INCONCLUSIVE, good->name,
               "HTTP %d/%d transport=%s/%s CN=%s/%s conn=%s/%s", a->http_status, b->http_status,
               a->transport, b->transport, a->client_cn, b->client_cn,
               a->tls_conn[0] ? a->tls_conn : "-", b->tls_conn[0] ? b->tls_conn : "-");
        if (bad->wrong_ca) {
            // IDF can report the X.509 error as a positive magnitude and leave flags empty.
            // Both valid controls verify the same name and certificate. Only the trust anchor
            // changes.
            bool verify_error = r->err == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED ||
                                r->err == -MBEDTLS_ERR_X509_CERT_VERIFY_FAILED ||
                                (r->flags & MBEDTLS_X509_BADCERT_NOT_TRUSTED);
            record(probe_trust(r, before_ok && after_ok, true, verify_error), bad->name,
                   "controls=%d/%d handshake=%d HTTP=%d err=%d flags=0x%lx", before_ok, after_ok,
                   r->connected, r->http_status, r->err, (unsigned long)r->flags);
        } else {
            bool refused =
                fresh && probe_tls_refusal(ev_text, before->newest, peer, a->tls_conn, b->tls_conn);
            record(probe_trust(r, before_ok && after_ok, false, refused), bad->name,
                   "controls=%d/%d handshake=%d HTTP=%d err=%d | Core tls-fail between conn %s and "
                   "%s: %d%s",
                   before_ok, after_ok, r->connected, r->http_status, r->err,
                   a->tls_conn[0] ? a->tls_conn : "-", b->tls_conn[0] ? b->tls_conn : "-", refused,
                   fresh ? "" : " (no complete event read)");
        }
    }
}
#endif

static bool restore(const char *original)
{
    char current[20];
    return lab_read_profile(current, sizeof current) &&
           (!strcmp(current, original) || select_profile(original) == PASS);
}

static bool clear_original(nvs_handle_t n)
{
    return nvs_erase_key(n, "original") == ESP_OK && nvs_commit(n) == ESP_OK;
}

void probe_recover(void)
{
    nvs_handle_t n;
    lab_set_note("ready");
    if (nvs_open("lab_probe", NVS_READWRITE, &n) != ESP_OK)
        return;
    char *saved = malloc(REPORT_SIZE);
    size_t size = REPORT_SIZE;
    if (saved && nvs_get_blob(n, "report", saved, &size) == ESP_OK && size &&
        saved[size - 1] == 0) {
        portENTER_CRITICAL(&guard);
        used = strlcpy(report, saved, sizeof report);
        portEXIT_CRITICAL(&guard);
    }
    free(saved);
    char original[20];
    size = sizeof original;
    if (nvs_get_str(n, "original", original, &size) == ESP_OK) {
        portENTER_CRITICAL(&guard);
        used = 0;
        report[0] = 0;
        portEXIT_CRITICAL(&guard);
        bool restored = restore(original);
        record(INCONCLUSIVE, "previous run", "Stick restarted before completion");
        record(restored ? PASS : INCONCLUSIVE, "recovery", "original profile %s", original);
        if (nvs_set_blob(n, "report", report, used + 1) == ESP_OK && nvs_commit(n) == ESP_OK &&
            restored)
            clear_original(n);
        lab_set_note(restored ? "interrupted; AP restored" : "AP recovery pending");
    }
    nvs_close(n);
}

void probe_run(void)
{
    nvs_handle_t n;
    char original[20];
    if (nvs_open("lab_probe", NVS_READWRITE, &n) != ESP_OK) {
        lab_set_note("NVS unavailable");
        return;
    }
    size_t len = sizeof original;
    esp_err_t pending = nvs_get_str(n, "original", original, &len);
    if (pending == ESP_OK && restore(original) && clear_original(n))
        pending = ESP_ERR_NVS_NOT_FOUND;
    if (pending != ESP_ERR_NVS_NOT_FOUND || !lab_read_profile(original, sizeof original) ||
        lab_profile_find(original) < 0 || nvs_set_str(n, "original", original) != ESP_OK ||
        nvs_commit(n) != ESP_OK) {
        lab_set_note("could not save AP baseline");
        nvs_close(n);
        return;
    }
    portENTER_CRITICAL(&guard);
    report[0] = latest[0] = 0;
    used = 0;
    memset(counts, 0, sizeof counts);
    portEXIT_CRITICAL(&guard);
    clock_sample_t a = sample();
    profile_cases();
    clock_sample_t b = sample();
    continuity("profiles", a, b);
    negative_cases();
    a = sample();
    continuity("negative joins", b, a);
#if LAB_TLS
    if (select_profile("wpa3") == PASS) {
        lab_result_t link = {.profile = lab_profile_find("wpa3")};
        probe_ev_head_t before;
        events(0, &before);
        memset(tls, 0, sizeof tls);
        probe_join(&link, NULL, tls_requests);
        if (link.got_ip)
            tls_checks(link.ip, &before);
        else
            record(INCONCLUSIVE, "TLS", "no lab address");
    } else
        record(INCONCLUSIVE, "TLS", "WPA3 profile unavailable");
#else
    record(INCONCLUSIVE, "TLS", "no certificates in this build");
#endif
    b = sample();
    continuity("TLS", a, b);
    bool restored = restore(original);
    record(restored ? PASS : INCONCLUSIVE, "restore", "management readback of %s: %d", original,
           restored);
    char summary[40];
    snprintf(summary, sizeof summary, "%u pass, %u fail, %u inconclusive", counts[PASS],
             counts[FAIL_CORE] + counts[FAIL_STICK] + counts[FAIL_UNKNOWN], counts[INCONCLUSIVE]);
    bool saved = nvs_set_blob(n, "report", report, used + 1) == ESP_OK && nvs_commit(n) == ESP_OK;
    if (saved && restored)
        saved = clear_original(n);
    nvs_close(n);
    lab_set_note(saved ? summary : "could not save final report");
}
