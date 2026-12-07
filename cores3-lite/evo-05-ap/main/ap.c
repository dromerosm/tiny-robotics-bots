// ap: the lab access point. See ap.h.
#include "ap.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_netif_net_stack.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_wifi_ap_get_sta_list.h"
#include "dhcpserver/dhcpserver.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "events.h"
#include "firewall.h"
#include "tr_ota_parts.h"

static const char *TAG = "ap";

typedef struct {
    ap_profile_t pub;
    wifi_auth_mode_t auth;
    wifi_cipher_type_t cipher;
    bool pmf_required;
    wifi_sae_pwe_method_t pwe;
    bool sae_ext;
    bool compatible;
} profile_t;

// Every mode the ESP32-S3 can offer as an access point (ESP-IDF 6.1). WEP,
// WAPI, OWE transition mode and Enterprise are not possible as an AP.
static const profile_t profiles[] = {
    {{"open", "Open", "no security at all", false},
     WIFI_AUTH_OPEN,
     WIFI_CIPHER_TYPE_NONE,
     false,
     WPA3_SAE_PWE_UNSPECIFIED,
     false,
     false},
    {{"owe", "OWE", "Enhanced Open: no password, but encrypted (OWE-only, PMF required)", false},
     WIFI_AUTH_OWE,
     WIFI_CIPHER_TYPE_CCMP,
     true,
     WPA3_SAE_PWE_UNSPECIFIED,
     false,
     false},
    {{"wpa", "WPA (TKIP)", "WPA1 with TKIP: old and broken, for tests only", true},
     WIFI_AUTH_WPA_PSK,
     WIFI_CIPHER_TYPE_TKIP,
     false,
     WPA3_SAE_PWE_UNSPECIFIED,
     false,
     false},
    {{"wpa-wpa2", "WPA/WPA2 mixed", "WPA1 and WPA2, TKIP and CCMP", true},
     WIFI_AUTH_WPA_WPA2_PSK,
     WIFI_CIPHER_TYPE_TKIP_CCMP,
     false,
     WPA3_SAE_PWE_UNSPECIFIED,
     false,
     false},
    {{"wpa2", "WPA2-PSK", "WPA2 with CCMP (AES), PMF optional", true},
     WIFI_AUTH_WPA2_PSK,
     WIFI_CIPHER_TYPE_CCMP,
     false,
     WPA3_SAE_PWE_UNSPECIFIED,
     false,
     false},
    {{"wpa2-pmf", "WPA2-PSK + PMF", "WPA2 with CCMP, PMF (802.11w) required", true},
     WIFI_AUTH_WPA2_PSK,
     WIFI_CIPHER_TYPE_CCMP,
     true,
     WPA3_SAE_PWE_UNSPECIFIED,
     false,
     false},
    {{"wpa2-wpa3", "WPA2/WPA3 mixed", "transition mode: WPA2-PSK and WPA3-SAE on one network",
      true},
     WIFI_AUTH_WPA2_WPA3_PSK,
     WIFI_CIPHER_TYPE_CCMP,
     false,
     WPA3_SAE_PWE_BOTH,
     false,
     false},
    {{"wpa3", "WPA3-SAE", "WPA3-SAE, PMF required, H2E and hunting-and-pecking", true},
     WIFI_AUTH_WPA3_PSK,
     WIFI_CIPHER_TYPE_CCMP,
     true,
     WPA3_SAE_PWE_BOTH,
     false,
     false},
    {{"wpa3-h2e", "WPA3-SAE H2E", "WPA3-SAE with hash-to-element only", true},
     WIFI_AUTH_WPA3_PSK,
     WIFI_CIPHER_TYPE_CCMP,
     true,
     WPA3_SAE_PWE_HASH_TO_ELEMENT,
     false,
     false},
    {{"wpa3-hnp", "WPA3-SAE H&P", "WPA3-SAE with hunting-and-pecking only", true},
     WIFI_AUTH_WPA3_PSK,
     WIFI_CIPHER_TYPE_CCMP,
     true,
     WPA3_SAE_PWE_HUNT_AND_PECK,
     false,
     false},
    {{"wpa3-gcmp", "WPA3 GCMP-256", "WPA3 with SAE-EXT-KEY and GCMP-256, H2E", true},
     WIFI_AUTH_WPA3_PSK,
     WIFI_CIPHER_TYPE_GCMP256,
     true,
     WPA3_SAE_PWE_HASH_TO_ELEMENT,
     true,
     false},
    {{"wpa3-compat", "WPA3 compatible",
      "WPA2 for most clients, WPA3-SAE for the ones with WPA3 compatibility mode", true},
     WIFI_AUTH_WPA2_PSK,
     WIFI_CIPHER_TYPE_CCMP,
     false,
     WPA3_SAE_PWE_BOTH,
     false,
     true},
};
#define N_PROFILES      ((int)(sizeof(profiles) / sizeof(profiles[0])))
#define DEFAULT_PROFILE 7 // wpa3

int ap_profile_count(void)
{
    return N_PROFILES;
}

const ap_profile_t *ap_profile(int index)
{
    return index >= 0 && index < N_PROFILES ? &profiles[index].pub : NULL;
}

int ap_profile_find(const char *key)
{
    for (int i = 0; i < N_PROFILES; i++) {
        if (strcmp(profiles[i].pub.key, key) == 0) {
            return i;
        }
    }
    return -1;
}

static SemaphoreHandle_t lock;
static ap_settings_t now;
static esp_netif_t *netif;
static volatile uint32_t version;
static volatile bool ready;

// Clients, kept from the events: the driver's list has no IP or name.
static ap_client_t clients[AP_MAX_CLIENTS];
static int n_clients;

#define N_EVENTS 8
static char events[N_EVENTS][AP_EVENT_LEN];
static int event_head, event_count;

static uint32_t uptime_s(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000000);
}

// Add an event line (also to the log, so GET /log keeps it). Call with lock held.
static void add_event(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void add_event(const char *fmt, ...)
{
    char text[AP_EVENT_LEN - 10];
    va_list args;
    va_start(args, fmt);
    vsnprintf(text, sizeof(text), fmt, args);
    va_end(args);
    const uint32_t s = uptime_s();
    snprintf(events[event_head], AP_EVENT_LEN, "%02lu:%02lu:%02lu %s",
             (unsigned long)(s / 3600 % 100), (unsigned long)(s / 60 % 60), (unsigned long)(s % 60),
             text);
    event_head = (event_head + 1) % N_EVENTS;
    if (event_count < N_EVENTS) {
        event_count++;
    }
    ESP_LOGI(TAG, "%s", text);
    version++;
    event_t e = {.kind = EV_WIFI, .ingress = EV_IF_LAB};
    // The AP driver reports no auth mode, cipher or SA reuse for a client.
    strlcpy(e.detail, text, sizeof(e.detail));
    if (strncmp(text, "join ", 5) == 0) {
        strlcat(e.detail, " auth=unknown cipher=unknown sa=unknown", sizeof(e.detail));
    }
    events_add(&e);
}

// The usual reasons an access point sees when a client leaves.
static const char *reason_name(int reason)
{
    switch (reason) {
        case WIFI_REASON_UNSPECIFIED:
            return "unspecified";
        case WIFI_REASON_AUTH_EXPIRE:
            return "auth expired";
        case WIFI_REASON_AUTH_LEAVE:
            return "left (deauth)";
        case WIFI_REASON_DISASSOC_DUE_TO_INACTIVITY:
            return "inactive";
        case WIFI_REASON_ASSOC_TOOMANY:
            return "too many clients";
        case WIFI_REASON_ASSOC_LEAVE:
            return "left";
        case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
            return "4-way handshake timeout (wrong password?)";
        case WIFI_REASON_GROUP_KEY_UPDATE_TIMEOUT:
            return "group key timeout";
        case WIFI_REASON_IE_IN_4WAY_DIFFERS:
            return "RSN IE differs in 4-way";
        case WIFI_REASON_INVALID_PMKID:
            return "invalid PMKID";
        case WIFI_REASON_BAD_CIPHER_OR_AKM:
        case WIFI_REASON_AKMP_INVALID:
        case WIFI_REASON_PAIRWISE_CIPHER_INVALID:
        case WIFI_REASON_CIPHER_SUITE_REJECTED:
            return "cipher or AKM not accepted";
        case WIFI_REASON_MIC_FAILURE:
            return "MIC failure";
        case WIFI_REASON_INVALID_RSN_IE_CAP:
            return "invalid RSN capabilities";
        default:
            return NULL;
    }
}

// The DHCP server (ESP-IDF 6.1) keeps the last name a client sent and never
// clears it, so its event can carry another client's name (esp-idf#19572).
// The firewall sees each DHCP request first and tells us what each client
// really sent in option 12 (ap_dhcp_seen), so no name is guessed.
#define N_SEEN 16
static struct {
    uint8_t mac[6];
    char name[sizeof(((ap_client_t *)0)->name)]; // "" if it sent none
} seen[N_SEEN];
static int seen_next;
static portMUX_TYPE seen_mux = portMUX_INITIALIZER_UNLOCKED;

void ap_dhcp_seen(const uint8_t *mac, const char *name, size_t len)
{
    taskENTER_CRITICAL(&seen_mux);
    int i = 0;
    while (i < N_SEEN && memcmp(seen[i].mac, mac, 6) != 0) {
        i++;
    }
    if (i == N_SEEN) {
        i = seen_next;
        seen_next = (seen_next + 1) % N_SEEN;
        memcpy(seen[i].mac, mac, 6);
    }
    // As the DHCP server does: a character that is not printable becomes '-'.
    size_t n = 0;
    for (; n < len && n + 1 < sizeof(seen[i].name); n++) {
        seen[i].name[n] = name[n] > ' ' && name[n] < 0x7f ? name[n] : '-';
    }
    seen[i].name[n] = 0;
    taskEXIT_CRITICAL(&seen_mux);
}

// The name the client sent. If its request was not seen (split across
// buffers), no name: the DHCP server's one may be another client's.
static void dhcp_name(const ip_event_assigned_ip_to_client_t *e, char *out, size_t size)
{
    out[0] = 0;
    taskENTER_CRITICAL(&seen_mux);
    for (int i = 0; i < N_SEEN; i++) {
        if (memcmp(seen[i].mac, e->mac, 6) == 0) {
            strlcpy(out, seen[i].name, size);
            break;
        }
    }
    taskEXIT_CRITICAL(&seen_mux);
}

static int find_client(const uint8_t *mac)
{
    for (int i = 0; i < n_clients; i++) {
        if (memcmp(clients[i].mac, mac, 6) == 0) {
            return i;
        }
    }
    return -1;
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STACONNECTED) {
        const wifi_event_ap_staconnected_t *e = data;
        int i = find_client(e->mac);
        if (i < 0 && n_clients < AP_MAX_CLIENTS) {
            i = n_clients++;
        }
        if (i >= 0) {
            memset(&clients[i], 0, sizeof(clients[i]));
            memcpy(clients[i].mac, e->mac, 6);
            clients[i].joined_s = uptime_s();
        }
        add_event("join " MACSTR " (aid %d)", MAC2STR(e->mac), e->aid);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STADISCONNECTED) {
        const wifi_event_ap_stadisconnected_t *e = data;
        const int i = find_client(e->mac);
        if (i >= 0) {
            clients[i] = clients[--n_clients];
        }
        const char *why = reason_name(e->reason);
        if (why) {
            add_event("leave " MACSTR ": %s", MAC2STR(e->mac), why);
        } else {
            add_event("leave " MACSTR ": reason %d", MAC2STR(e->mac), e->reason);
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_WRONG_PASSWORD) {
        const wifi_event_ap_wrong_password_t *e = data;
        add_event("wrong password " MACSTR, MAC2STR(e->mac));
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_START) {
        add_event("up: %s, channel %d", profiles[now.profile].pub.label, ap_channel());
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STOP) {
        add_event("stopped");
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) {
        // The home network may be on another channel: the AP moves with it.
        version++;
    } else if (base == IP_EVENT && id == IP_EVENT_ASSIGNED_IP_TO_CLIENT) {
        const ip_event_assigned_ip_to_client_t *e = data;
        char name[sizeof(((ap_client_t *)0)->name)];
        dhcp_name(e, name, sizeof(name));
        const int i = find_client(e->mac);
        if (i >= 0) {
            clients[i].ip = e->ip.addr;
            strlcpy(clients[i].name, name, sizeof(clients[i].name));
        }
        add_event("dhcp " IPSTR " %s", IP2STR(&e->ip), name);
    }
    xSemaphoreGive(lock);
}

// NVS: namespace "ap". The password is made on the first boot.
static void load(ap_settings_t *s)
{
    *s = (ap_settings_t){
        .profile = DEFAULT_PROFILE, .ssid = "cores3-lab", .channel = 6, .max_clients = 10};
    if (tr_ota_nvs_secret("ap", "pass", s->password, 12) != ESP_OK) {
        strlcpy(s->password, "change-me-now", sizeof(s->password));
    }
    nvs_handle_t nvs;
    if (nvs_open("ap", NVS_READONLY, &nvs) != ESP_OK) {
        return;
    }
    uint8_t v;
    size_t len = sizeof(s->ssid);
    char profile[16];
    size_t plen = sizeof(profile);
    if (nvs_get_str(nvs, "profile", profile, &plen) == ESP_OK && ap_profile_find(profile) >= 0) {
        s->profile = ap_profile_find(profile);
    }
    nvs_get_str(nvs, "ssid", s->ssid, &len);
    len = sizeof(s->password);
    nvs_get_str(nvs, "password", s->password, &len);
    if (nvs_get_u8(nvs, "hidden", &v) == ESP_OK) {
        s->hidden = v;
    }
    if (nvs_get_u8(nvs, "channel", &v) == ESP_OK && v >= 1 && v <= 13) {
        s->channel = v;
    }
    if (nvs_get_u8(nvs, "max", &v) == ESP_OK && v >= 1 && v <= AP_MAX_CLIENTS) {
        s->max_clients = v;
    }
    nvs_close(nvs);
}

static esp_err_t save(const ap_settings_t *s)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("ap", NVS_READWRITE, &nvs);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_str(nvs, "profile", profiles[s->profile].pub.key);
    err = err ?: nvs_set_str(nvs, "ssid", s->ssid);
    err = err ?: nvs_set_str(nvs, "password", s->password);
    err = err ?: nvs_set_u8(nvs, "hidden", s->hidden);
    err = err ?: nvs_set_u8(nvs, "channel", (uint8_t)s->channel);
    err = err ?: nvs_set_u8(nvs, "max", (uint8_t)s->max_clients);
    err = err ?: nvs_commit(nvs);
    nvs_close(nvs);
    return err;
}

// The channel: the home network's while the board is on it (one radio, so
// both networks share a channel), else the saved one.
static int pick_channel(const ap_settings_t *s)
{
    wifi_ap_record_t home;
    if (esp_wifi_sta_get_ap_info(&home) == ESP_OK && home.primary) {
        return home.primary;
    }
    return s->channel;
}

static esp_err_t configure(const ap_settings_t *s)
{
    const profile_t *p = &profiles[s->profile];
    wifi_config_t cfg = {0};
    wifi_ap_config_t *ap = &cfg.ap;
    // memcpy, not strlcpy: a 32-byte SSID fills the field with no terminator,
    // and ssid_len gives its length.
    ap->ssid_len = strlen(s->ssid);
    memcpy(ap->ssid, s->ssid, ap->ssid_len);
    if (p->pub.password) {
        strlcpy((char *)ap->password, s->password, sizeof(ap->password));
    }
    ap->channel = pick_channel(s);
    ap->authmode = p->auth;
    ap->pairwise_cipher = p->cipher;
    ap->ssid_hidden = s->hidden;
    ap->max_connection = s->max_clients;
    ap->beacon_interval = 100;
    ap->pmf_cfg.required = p->pmf_required;
    ap->sae_pwe_h2e = p->pwe;
    ap->sae_ext = p->sae_ext;
    ap->wpa3_compatible_mode = p->compatible;
    return esp_wifi_set_config(WIFI_IF_AP, &cfg);
}

static const char *check(const ap_settings_t *s)
{
    if (s->profile < 0 || s->profile >= N_PROFILES) {
        return "unknown profile\n";
    }
    const size_t ssid_len = strlen(s->ssid);
    if (ssid_len < 1 || ssid_len > 32) {
        return "ssid: 1 to 32 characters\n";
    }
    const size_t pass_len = strlen(s->password);
    if (profiles[s->profile].pub.password && (pass_len < 8 || pass_len > 63)) {
        return "password: 8 to 63 characters\n";
    }
    if (s->channel < 1 || s->channel > 13) {
        return "channel: 1 to 13\n";
    }
    if (s->max_clients < 1 || s->max_clients > AP_MAX_CLIENTS) {
        return "max: 1 to 15\n";
    }
    return NULL;
}

esp_err_t ap_start(void)
{
    lock = xSemaphoreCreateMutex();
    netif = esp_netif_create_default_wifi_ap();
    firewall_set_lab(esp_netif_get_netif_impl(netif));
    // DHCP offers no router and no DNS server: the lab has no way out, and a
    // phone keeps its mobile data for the Internet while it is on the lab.
    dhcps_offer_t offer = 0;
    esp_netif_dhcps_stop(netif);
    if (esp_netif_dhcps_option(netif, ESP_NETIF_OP_SET, ESP_NETIF_ROUTER_SOLICITATION_ADDRESS,
                               &offer, sizeof(offer)) != ESP_OK) {
        ESP_LOGW(TAG, "DHCP: could not stop offering a router");
    }
    esp_netif_dhcps_start(netif);
    load(&now);
    if (check(&now)) {
        ESP_LOGW(TAG, "saved settings are not valid, using the defaults");
        nvs_handle_t nvs;
        if (nvs_open("ap", NVS_READWRITE, &nvs) == ESP_OK) {
            nvs_erase_all(nvs);
            nvs_commit(nvs);
            nvs_close(nvs);
        }
        load(&now);
    }
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL));
    ESP_ERROR_CHECK(
        esp_event_handler_register(IP_EVENT, IP_EVENT_ASSIGNED_IP_TO_CLIENT, on_event, NULL));
    // tr_ota has started the radio as a station. It may be scanning or
    // joining right now, so try a few times.
    esp_err_t err = ESP_FAIL;
    for (int i = 0; i < 20 && err != ESP_OK; i++) {
        err = esp_wifi_set_mode(WIFI_MODE_APSTA);
        if (err == ESP_OK) {
            err = configure(&now);
        }
        if (err != ESP_OK) {
            vTaskDelay(pdMS_TO_TICKS(250));
        }
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "could not start the access point: %s", esp_err_to_name(err));
        return err;
    }
    ready = true;
    ESP_LOGI(TAG, "ap: up, \"%s\", %s", now.ssid, profiles[now.profile].pub.key);
    return ESP_OK;
}

bool ap_ready(void)
{
    return ready;
}

void ap_get(ap_settings_t *settings)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    *settings = now;
    xSemaphoreGive(lock);
}

const char *ap_apply(const ap_settings_t *settings)
{
    const char *problem = check(settings);
    if (problem) {
        return problem;
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    const ap_settings_t old = now;
    now = *settings;
    n_clients = 0; // they drop off when the network changes
    xSemaphoreGive(lock);
    esp_err_t err = configure(settings);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "set_config: %s, back to the old settings", esp_err_to_name(err));
        xSemaphoreTake(lock, portMAX_DELAY);
        now = old;
        xSemaphoreGive(lock);
        configure(&old);
        return "the radio refused these settings\n";
    }
    if (save(settings) != ESP_OK) {
        ESP_LOGW(TAG, "settings not saved");
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    add_event("now %s, \"%s\"", profiles[settings->profile].pub.key, settings->ssid);
    xSemaphoreGive(lock);
    return NULL;
}

int ap_clients(ap_client_t *out, int max)
{
    // The driver knows the signal; the events know the IP and name.
    wifi_sta_list_t list = {0};
    const bool have_list = esp_wifi_ap_get_sta_list(&list) == ESP_OK;
    xSemaphoreTake(lock, portMAX_DELAY);
    int n = 0;
    for (int i = 0; i < n_clients && n < max; i++) {
        out[n] = clients[i];
        out[n].rssi = 0;
        for (int k = 0; have_list && k < list.num; k++) {
            if (memcmp(list.sta[k].mac, clients[i].mac, 6) == 0) {
                out[n].rssi = list.sta[k].rssi;
            }
        }
        n++;
    }
    xSemaphoreGive(lock);
    return n;
}

// The radio's channel, not the AP's settings: when the board joins the home
// network on another channel, the AP moves there and its settings still say
// the old one.
int ap_channel(void)
{
    uint8_t primary = 0;
    wifi_second_chan_t second;
    if (esp_wifi_get_channel(&primary, &second) == ESP_OK) {
        return primary;
    }
    return 0;
}

int ap_active_profile(void)
{
    return now.profile;
}

uint32_t ap_ip(void)
{
    esp_netif_ip_info_t ip = {0};
    if (netif && esp_netif_get_ip_info(netif, &ip) == ESP_OK) {
        return ip.ip.addr;
    }
    return 0;
}

int ap_events(char (*lines)[AP_EVENT_LEN], int max)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    const int n = event_count < max ? event_count : max;
    for (int i = 0; i < n; i++) {
        const int at = (event_head - n + i + N_EVENTS) % N_EVENTS;
        strlcpy(lines[i], events[at], AP_EVENT_LEN);
    }
    xSemaphoreGive(lock);
    return n;
}

uint32_t ap_version(void)
{
    return version;
}

void ap_status(char *text, size_t size)
{
    if (!ready) {
        snprintf(text, size, "lab network: starting\n");
        return;
    }
    ap_settings_t s;
    ap_get(&s);
    xSemaphoreTake(lock, portMAX_DELAY);
    const int n = n_clients;
    xSemaphoreGive(lock);
    snprintf(text, size, "lab network: \"%s\", %s, channel %d, %d client%s\n", s.ssid,
             profiles[s.profile].pub.label, ap_channel(), n, n == 1 ? "" : "s");
}
