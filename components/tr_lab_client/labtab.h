// The lab profiles and the results, with no ESP-IDF types, so the host tests
// can build them (tests/host/test_labtab.c).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// What the stick asks for when it joins. lab.c maps these to wifi_config_t.
typedef enum { LAB_MIN_OPEN, LAB_MIN_OWE, LAB_MIN_WPA, LAB_MIN_WPA2, LAB_MIN_WPA3 } lab_min_t;
typedef enum { LAB_PWE_BOTH, LAB_PWE_HNP, LAB_PWE_H2E } lab_pwe_t;

typedef struct {
    const char *key;   // as the access point names it: POST /ap?profile=<key>
    const char *label; // short, for the screen
    bool password;     // needs the lab password
    lab_min_t min;     // the weakest security the stick accepts
    bool pmf_required; // the stick refuses a link without PMF
    lab_pwe_t pwe;     // how SAE may make its password element
} lab_profile_t;

#define LAB_AUTO (-1) // join with whatever the access point offers

int lab_profile_count(void);
const lab_profile_t *lab_profile(int index); // NULL out of range
int lab_profile_find(const char *key);       // -1 if unknown
const char *lab_pwe_name(lab_pwe_t pwe);

// One try to join the lab network.
typedef struct {
    int profile;  // index, or LAB_AUTO
    bool done;    // tried
    bool joined;  // associated and keys set
    bool got_ip;  // DHCP gave an address
    bool reached; // the access point answered over HTTP
    int ap_set;   // test mode: 1 the access point took the profile, 0 no, -1 not asked
    char advertised[16];
    int me_status;
    char auth[16];       // auth mode of the link, as the stick saw it
    char cipher[24];     // pairwise / group cipher
    int rssi;            // dBm
    uint32_t ip;         // network order, as lwIP keeps it
    uint32_t join_ms;    // from connect to associated
    uint32_t ip_ms;      // from connect to an address
    char ap_profile[16]; // the profile the access point says it runs (GET :8080/me)
    int ap_rssi;         // how the access point hears the stick, dBm (0: unknown)
    int pings;           // ping replies from the access point, of 5
    int tries;           // connects it took (up to 2)
    int first_reason;    // why the first connect failed, when it took two
    int reason;          // last disconnect reason (0: none)
    char why[48];        // the failure in words, empty if it passed
} lab_result_t;

// A pass: associated with the profile's security and an address from DHCP.
// The DHCP exchange already runs over the new keys, both ways. Ping and the
// AP's page are extras: the AP's firewall may block them.
bool lab_passed(const lab_result_t *r);
// The disconnect reasons a lab test meets, in words. NULL for the others.
const char *lab_reason_name(int reason);
// "profile: wpa3 (" -> "wpa3": the first line of the access point's GET /ap.
bool lab_parse_ap_profile(const char *text, char *key, size_t size);
// The access point's GET http://192.168.4.1:8080/me (key=value lines): the
// profile it runs and the RSSI it hears from us. False without a profile.
bool lab_parse_me(const char *text, char *profile, size_t size, int *rssi);
// TLS to the access point, from the lab (cores3-lite/evo-05-ap): 443 checks
// the server only, 8443 wants a client certificate from the lab CA too.
typedef struct {
    const char *name; // short, for the screen
    int port;
    const char *transport; // what the AP's /me should say: "https" or "mtls"
    bool wrong_ca;         // verify the server with a CA that did not sign it
    bool client_cert;      // send the stick's client certificate
    bool expect_ok;        // the handshake should pass
} lab_tls_case_t;

typedef struct {
    bool done;
    int http_status;
    bool connected;     // the handshake passed
    char transport[8];  // GET /me over the link: "https" or "mtls"
    uint32_t ms;        // handshake (with the TCP connect)
    int err;            // esp-tls / mbedTLS error when it failed (0: none)
    uint32_t flags;     // certificate verify flags (mbedTLS)
    char client_cn[24]; // what the AP saw as our certificate's name
    char tls_conn[12];  // the AP's connection number, as in its tls-ok event (evo-05)
} lab_tls_result_t;

int lab_tls_case_count(void);
const lab_tls_case_t *lab_tls_case(int index);
// As expected: passes when it should, fails when it should.
bool lab_tls_as_expected(const lab_tls_case_t *c, const lab_tls_result_t *r);
// "key=" in the AP's key=value lines. False if missing or too long.
bool lab_parse_value(const char *text, const char *key, char *out, size_t size);
void lab_tls_row(const lab_tls_case_t *c, const lab_tls_result_t *r, char *out, size_t size);

// Negative joins: the stick asks for something the access point should not
// give (a wrong password, the other SAE method), plus one known downgrade.
typedef struct {
    const char *name;    // short, for the screen
    const char *ap;      // the profile the access point runs for the case
    bool wrong_password; // the stick sends a password that is not the lab's
    lab_min_t min;       // the weakest security the stick accepts
    lab_pwe_t pwe;       // the SAE method the stick allows
    bool no_compat;      // the stick turns off WPA3 compatible mode
    bool expect_join;    // the join should pass (a downgrade we want to see)
    const char *auth;    // with expect_join: the auth the link should have
} lab_neg_case_t;

int lab_neg_case_count(void);
const lab_neg_case_t *lab_neg_case(int index);
// As expected: the access point ran the case's profile, and the join failed
// for a reason the stick got from the radio, or passed with the right auth.
bool lab_neg_as_expected(const lab_neg_case_t *c, const lab_result_t *r);
void lab_neg_row(const lab_neg_case_t *c, const lab_result_t *r, char *out, size_t size);

// One line per result, for the screen and GET /lab (no newline).
void lab_row(const lab_result_t *r, char *out, size_t size);
// The results of a test run as an HTML table.
size_t lab_table_html(const lab_result_t *rows, int n, char *out, size_t size);
