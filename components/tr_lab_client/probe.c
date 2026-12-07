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

static int isolation_status;
static bool management_body;
static void check_lab_side(void)
{
    char body[160], key[20];
    isolation_status = lab_http(HTTP_METHOD_GET, "http://192.168.4.1/ap", false, body, sizeof body);
    management_body = isolation_status == 200 && lab_parse_ap_profile(body, key, sizeof key);
}

static void profile_cases(void)
{
    for (int i = 0; i < lab_profile_count(); i++) {
        const char *key = lab_profile(i)->key;
        lab_result_t r = {.profile = i};
        verdict_t selected = select_profile(key);
        if (selected != PASS) {
            record(selected, key, "management readback did not confirm requested profile");
            continue;
        }
        bool isolation = !strcmp(key, "wpa3");
        char previous[1800] = "";
        bool baseline = isolation && management("ap", previous, sizeof previous) == 200;
        isolation_status = 0;
        management_body = false;
        probe_join(&r, NULL, isolation ? check_lab_side : NULL);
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

        verdict_t radio = probe_radio(key, &r);
        record(radio, "profile observation", "%s advertised=%s associated=%s cipher=%s", key,
               r.advertised, r.auth, r.cipher);
        if (isolation) {
            char current[20], drops[2048], match[100];
            const unsigned char *ip = (const unsigned char *)&r.ip;
            snprintf(match, sizeof match, "dropped %u.%u.%u.%u > 192.168.4.1 proto 6 port 80 ",
                     ip[0], ip[1], ip[2], ip[3]);
            bool admin = lab_read_profile(current, sizeof current) && !strcmp(current, key);
            bool dropped = management("ap", drops, sizeof drops) == 200 && strstr(drops, match);
            bool fresh = baseline && dropped && !strstr(previous, match);
            record(management_body ? FAIL_CORE
                   : valid && admin && (isolation_status == 403 || (isolation_status < 0 && fresh))
                       ? PASS
                       : INCONCLUSIVE,
                   "lab isolation", "lab /me=%d admin GET=%d home control=%d matching drop=%d",
                   r.me_status, isolation_status, admin, dropped);
        }
    }
}

// Keep only the newest timestamped wrong-password event for this station.
static bool refusal_event(char *out, size_t size)
{
    char body[2304], marker[48];
    uint8_t mac[6];
    out[0] = 0;
    if (esp_wifi_get_mac(WIFI_IF_STA, mac) != ESP_OK || management("ap", body, sizeof body) != 200)
        return false;
    snprintf(marker, sizeof marker, "wrong password %02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1],
             mac[2], mac[3], mac[4], mac[5]);
    char *start = strstr(body, "\nevents:\n");
    if (!start)
        return false;
    char *next = NULL;
    for (char *line = strtok_r(start, "\n", &next); line; line = strtok_r(NULL, "\n", &next)) {
        if (strstr(line, marker))
            strlcpy(out, line, size);
    }
    return true;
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
        char earlier[96], later[96];
        bool baseline = c->wrong_password && refusal_event(earlier, sizeof earlier);
        if (lab_wait_home() && valid_link(&a, c->ap))
            probe_join(&r, c, NULL);
        bool refused =
            baseline && refusal_event(later, sizeof later) && later[0] && strcmp(earlier, later);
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

static void tls_checks(void)
{
    for (int i = 0; i < 4; i += 2) {
        const lab_tls_case_t *good = lab_tls_case(i), *bad = lab_tls_case(i + 1);
        lab_tls_result_t a, r, b;
        lab_tls_request(good, &a);
        lab_tls_request(bad, &r);
        lab_tls_request(good, &b);
        bool before = tls_control(good, &a), after = tls_control(good, &b);
        record(before && after ? PASS : INCONCLUSIVE, good->name,
               "HTTP %d/%d transport=%s/%s CN=%s/%s", a.http_status, b.http_status, a.transport,
               b.transport, a.client_cn, b.client_cn);
        // IDF can report the X.509 error as a positive magnitude and leave flags empty.
        // Both valid controls verify the same name and certificate. Only the trust anchor changes.
        bool verify_error = r.err == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED ||
                            r.err == -MBEDTLS_ERR_X509_CERT_VERIFY_FAILED ||
                            (r.flags & MBEDTLS_X509_BADCERT_NOT_TRUSTED);
        record(probe_trust(&r, before && after, bad->wrong_ca, verify_error), bad->name,
               "controls=%d/%d handshake=%d HTTP=%d err=%d flags=0x%lx", before, after, r.connected,
               r.http_status, r.err, (unsigned long)r.flags);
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
        probe_join(&link, NULL, tls_checks);
        if (!link.got_ip)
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
