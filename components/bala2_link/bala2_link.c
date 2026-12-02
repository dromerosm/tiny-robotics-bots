// bala2_link: Wi-Fi, updates over Wi-Fi and a small web server for BALA2 Fire.
// See include/bala2_link.h and README.md.
//
//   Wi-Fi   At boot the robot scans for the home networks set at build time
//           (WIFI_ENV, see README.md) and joins the strongest one. If none is
//           in range, or it can't join, it makes its own network instead:
//           "BALA2-xxxx" (end of the MAC), WPA2, robot at 192.168.4.1.
//   Key     12 characters, made at random on the first boot, saved in NVS,
//           and shown on the screen and the serial port. It is the password
//           of the robot's own network, and it opens the command link (UDP
//           and POST /cmd).
//   Token   16 other characters, made the same way, for updates only. Shown
//           on the serial port only, never on the screen.
//   mDNS    The robot is bala2.local on both kinds of network.
//   UDP     Port 4210. Send "key <key>" first; then send any line to the
//           robot (a command like "kp 30", or "hb" as a heartbeat), and it
//           sends its telemetry back to you. Other senders are ignored.
//   OTA     POST the app image (build/<app>.bin, not the merged image) to
//           http://bala2.local/update, with the header "X-Token: <token>".
//   Host    Every web request must name the robot in its Host header
//           (bala2.local or its address), so a web page on another site
//           cannot reach it through DNS rebinding.
//
// Everything here runs on core 0. A control loop on core 1 only calls
// link_alive() and link_updating(), which read one word each.
#include "bala2_link.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_app_desc.h"
#include "esp_check.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#if CONFIG_BALA2_LINK_QEMU_ETH
#include "esp_eth.h"
#include "esp_eth_mac_openeth.h"
#endif
#include "lwip/sockets.h"
#include "mdns.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "tr_guard.h"
#include "tr_ota_parts.h"

static const char *TAG = "link";

#define HOSTNAME     "bala2"
#define QUIET_MS     1000  // without a UDP packet for this long = link lost
#define JOIN_MS      10000 // time to get an address on a home network
#define TRIAL_STARTS 3     // a new app that fails this many starts goes back
#define TRIAL_OK_MS  15000 // link up for this long: the new app stays
#define NVS_SPACE    "link"
#define KEY_CHARS    12
#define TOKEN_CHARS  16
#define BAD_KEY_MS   1000 // after a wrong key over UDP, no new try for this long

typedef struct {
    const char *ssid;
    const char *password;
} home_net_t;

static const home_net_t home_nets[] = {
    {CONFIG_BALA2_WIFI_SSID_01, CONFIG_BALA2_WIFI_PASSWORD_01},
    {CONFIG_BALA2_WIFI_SSID_02, CONFIG_BALA2_WIFI_PASSWORD_02},
};

static link_callbacks_t cbs;
static char ssid[33];
static char password[KEY_CHARS + 1]; // the key: own network and commands
static char token[TOKEN_CHARS + 1];   // updates only
static char ip[16] = LINK_IP;
static volatile bool on_home; // joined a home network (station)
static volatile bool got_ip;
static volatile bool updating;
static volatile bool on_trial; // a new app that has not shown a working link yet
static int sock = -1;
// The UDP peer. The lock keeps a reader from seeing half of a new address.
static portMUX_TYPE peer_lock = portMUX_INITIALIZER_UNLOCKED;
static struct sockaddr_in peer;
static volatile bool have_peer;
// Time of the last UDP packet, in ms. 32 bits on purpose: the control loop on
// the other core reads it, and one word cannot be seen half written.
static volatile uint32_t last_rx_ms;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

const char *link_ssid(void)
{
    return ssid;
}
const char *link_password(void)
{
    return password;
}
const char *link_ip(void)
{
    return ip;
}
bool link_on_home(void)
{
    return on_home;
}

int link_rssi(void)
{
    wifi_ap_record_t ap;
    return on_home && esp_wifi_sta_get_ap_info(&ap) == ESP_OK ? ap.rssi : 0;
}

const char *link_last_restart(void)
{
    switch (esp_reset_reason()) {
        case ESP_RST_POWERON:
            return "power on";
        case ESP_RST_BROWNOUT:
            return "brownout";
        case ESP_RST_PANIC:
            return "crash";
        case ESP_RST_INT_WDT:
        case ESP_RST_TASK_WDT:
        case ESP_RST_WDT:
            return "watchdog";
        case ESP_RST_SW:
            return "software";
        default:
            return "other";
    }
}

void link_power_save(bool on)
{
    esp_wifi_set_ps(on ? WIFI_PS_MIN_MODEM : WIFI_PS_NONE);
}

bool link_updating(void)
{
    return updating;
}

bool link_alive(void)
{
    return !have_peer || now_ms() - last_rx_ms < QUIET_MS;
}

void link_send(const char *line)
{
    if (sock < 0 || !have_peer) {
        return;
    }
    struct sockaddr_in to;
    portENTER_CRITICAL(&peer_lock);
    to = peer;
    portEXIT_CRITICAL(&peer_lock);
    sendto(sock, line, strlen(line), 0, (struct sockaddr *)&to, sizeof(to));
}

static esp_err_t start_nvs(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_RETURN_ON_ERROR(nvs_flash_erase(), TAG, "nvs erase");
        err = nvs_flash_init();
    }
    return err;
}

// ---- A new app is on trial ----
//
// The Fire's bootloader has no rollback, and a new bootloader can only go in
// over USB. So the app does it: the update writes "trial" = 1 before it
// restarts, each start of the new app adds 1, and a link that stays up for
// TRIAL_OK_MS sets it back to 0. A new app that reaches TRIAL_STARTS first
// (it crashes, hangs or has no link) sets the old app to boot and restarts.
// It cannot help with an app that crashes before link_guard() runs.

static void set_trial(uint8_t starts)
{
    nvs_handle_t nvs;
    if (nvs_open(NVS_SPACE, NVS_READWRITE, &nvs) == ESP_OK) {
        if (nvs_set_u8(nvs, "trial", starts) == ESP_OK) {
            nvs_commit(nvs);
        }
        nvs_close(nvs);
    }
}

void link_guard(void)
{
    nvs_handle_t nvs;
    uint8_t starts = 0;
    if (start_nvs() != ESP_OK || nvs_open(NVS_SPACE, NVS_READONLY, &nvs) != ESP_OK) {
        return; // no storage yet: a first boot, not a trial
    }
    nvs_get_u8(nvs, "trial", &starts);
    nvs_close(nvs);
    if (starts == 0) {
        return;
    }
    if (starts < TRIAL_STARTS) {
        on_trial = true;
        set_trial(starts + 1);
        ESP_LOGW(TAG, "new app on trial, start %d of %d", starts, TRIAL_STARTS);
        return;
    }
    // With two app slots, the "next update" slot is the one with the old app.
    // esp_ota_set_boot_partition() checks that image before it accepts it.
    set_trial(0);
    const esp_partition_t *old = esp_ota_get_next_update_partition(NULL);
    if (old && esp_ota_set_boot_partition(old) == ESP_OK) {
        ESP_LOGE(TAG, "new app failed %d starts, back to the app in %s", TRIAL_STARTS, old->label);
        esp_restart();
    }
    ESP_LOGE(TAG, "new app failed %d starts, and there is no old app to go back to", TRIAL_STARTS);
}

// Read the key and the token from NVS, or make them on the first boot. Call
// it after the radio has started: only then is esp_random() truly random.
// A robot that had only the key keeps it (it is on its screen), and gets a
// new token, which it shows on the serial port.
static esp_err_t load_secrets(void)
{
    ESP_RETURN_ON_ERROR(tr_ota_nvs_secret(NVS_SPACE, "ap_pass", password, KEY_CHARS), TAG, "key");
    return tr_ota_nvs_secret(NVS_SPACE, "token", token, TOKEN_CHARS);
}

static void on_wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED && on_home) {
        // The home link dropped: join again. If the robot was balancing, its
        // heartbeat stops and the control loop stops it.
        got_ip = false;
        esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *ev = (const ip_event_got_ip_t *)data;
        snprintf(ip, sizeof(ip), IPSTR, IP2STR(&ev->ip_info.ip));
        got_ip = true;
    }
}

// The strongest home network in range, or NULL.
static const home_net_t *strongest_home(int *rssi)
{
    if (!home_nets[0].ssid[0] && !home_nets[1].ssid[0]) {
        return NULL; // none set at build time: no need to scan
    }
    if (esp_wifi_scan_start(NULL, true) != ESP_OK) {
        return NULL;
    }
    static wifi_ap_record_t aps[20]; // the scan gives the strongest ones first
    uint16_t found = sizeof(aps) / sizeof(aps[0]);
    if (esp_wifi_scan_get_ap_records(&found, aps) != ESP_OK) {
        return NULL;
    }
    const home_net_t *best = NULL;
    for (int i = 0; i < found; i++) {
        for (size_t k = 0; k < sizeof(home_nets) / sizeof(home_nets[0]); k++) {
            const home_net_t *net = &home_nets[k];
            if (net->ssid[0] && !strcmp(net->ssid, (const char *)aps[i].ssid) &&
                (!best || aps[i].rssi > *rssi)) {
                best = net;
                *rssi = aps[i].rssi;
            }
        }
    }
    return best;
}

// Try the home networks. True once the robot has an address there.
static bool join_home(void)
{
    int rssi = 0;
    const home_net_t *net = strongest_home(&rssi);
    if (!net) {
        ESP_LOGI(TAG, "no home network in range");
        return false;
    }
    ESP_LOGI(TAG, "joining %s (%d dBm)", net->ssid, rssi);
    wifi_config_t cfg = {0};
    strlcpy((char *)cfg.sta.ssid, net->ssid, sizeof(cfg.sta.ssid));
    strlcpy((char *)cfg.sta.password, net->password, sizeof(cfg.sta.password));
    // With a password, WPA2 at least: never an open network with the same name.
    cfg.sta.threshold.authmode = net->password[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    if (esp_wifi_set_config(WIFI_IF_STA, &cfg) != ESP_OK) {
        return false;
    }
    on_home = true;
    esp_wifi_connect();
    for (int i = 0; i < JOIN_MS / 100 && !got_ip; i++) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (!got_ip) {
        ESP_LOGW(TAG, "could not join %s", net->ssid);
        on_home = false;
        esp_wifi_disconnect();
        return false;
    }
    strlcpy(ssid, net->ssid, sizeof(ssid));
    return true;
}

// The robot's own network, at 192.168.4.1.
static esp_err_t start_ap(void)
{
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    snprintf(ssid, sizeof(ssid), "BALA2-%02X%02X", mac[4], mac[5]);
    wifi_config_t cfg = {0};
    strlcpy((char *)cfg.ap.ssid, ssid, sizeof(cfg.ap.ssid));
    cfg.ap.ssid_len = strlen(ssid);
    strlcpy((char *)cfg.ap.password, password, sizeof(cfg.ap.password));
    cfg.ap.channel = 6;
    cfg.ap.max_connection = 2;
    cfg.ap.authmode = WIFI_AUTH_WPA2_PSK;
    // The access point's network interface is only made when it is needed.
    ESP_RETURN_ON_FALSE(esp_netif_create_default_wifi_ap(), ESP_FAIL, TAG, "ap netif");
    ESP_RETURN_ON_ERROR(esp_wifi_stop(), TAG, "wifi stop");
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_AP), TAG, "ap mode");
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_AP, &cfg), TAG, "ap config");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "ap start");
    strlcpy(ip, LINK_IP, sizeof(ip));
    return ESP_OK;
}

#if CONFIG_BALA2_LINK_QEMU_ETH
// The emulator has no Wi-Fi radio, but QEMU's ESP32 has an Ethernet card
// (open_eth). HTTP and UDP run over it as they do over Wi-Fi.
static void on_eth_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    const ip_event_got_ip_t *ev = (const ip_event_got_ip_t *)data;
    snprintf(ip, sizeof(ip), IPSTR, IP2STR(&ev->ip_info.ip));
    got_ip = true;
}

static esp_err_t start_eth(void)
{
    const esp_netif_config_t netif_cfg = ESP_NETIF_DEFAULT_ETH();
    esp_netif_t *netif = esp_netif_new(&netif_cfg);
    ESP_RETURN_ON_FALSE(netif, ESP_FAIL, TAG, "eth netif");
    const eth_mac_config_t mac_cfg = ETH_MAC_DEFAULT_CONFIG();
    eth_phy_config_t phy_cfg = ETH_PHY_DEFAULT_CONFIG();
    phy_cfg.autonego_timeout_ms = 100;
    esp_eth_mac_t *mac = esp_eth_mac_new_openeth(&mac_cfg);
    esp_eth_phy_t *phy = esp_eth_phy_new_generic(&phy_cfg);
    ESP_RETURN_ON_FALSE(mac && phy, ESP_FAIL, TAG, "eth mac and phy");
    const esp_eth_config_t cfg = ETH_DEFAULT_CONFIG(mac, phy);
    esp_eth_handle_t eth = NULL;
    ESP_RETURN_ON_ERROR(esp_eth_driver_install(&cfg, &eth), TAG, "eth driver");
    ESP_RETURN_ON_ERROR(esp_netif_attach(netif, esp_eth_new_netif_glue(eth)), TAG, "eth attach");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP, on_eth_ip, NULL),
                        TAG, "ip events");
    ESP_RETURN_ON_ERROR(esp_eth_start(eth), TAG, "eth start");
    strlcpy(ssid, "QEMU Ethernet", sizeof(ssid));
    for (int i = 0; i < JOIN_MS / 100 && !got_ip; i++) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    ESP_LOGI(TAG, "Ethernet (emulator), robot at %s", got_ip ? ip : "no address");
    return ESP_OK;
}
#endif

static esp_err_t start_wifi(void)
{
    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "netif");
    esp_err_t err = esp_event_loop_create_default();
    ESP_RETURN_ON_FALSE(err == ESP_OK || err == ESP_ERR_INVALID_STATE, err, TAG, "event loop");
#if CONFIG_BALA2_LINK_QEMU_ETH
    ESP_RETURN_ON_ERROR(load_secrets(), TAG, "secrets");
    return start_eth();
#endif
    esp_netif_t *sta = esp_netif_create_default_wifi_sta();
    ESP_RETURN_ON_FALSE(sta, ESP_FAIL, TAG, "sta netif");
    esp_netif_set_hostname(sta, HOSTNAME);
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&init), TAG, "wifi init");
    // The networks come from the build, so the driver need not save them: no
    // flash writes from Wi-Fi.
    ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), TAG, "wifi storage");
    ESP_RETURN_ON_ERROR(
        esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi_event, NULL), TAG,
        "wifi events");
    ESP_RETURN_ON_ERROR(
        esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi_event, NULL), TAG,
        "ip events");
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "sta mode");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "wifi start");
    ESP_RETURN_ON_ERROR(load_secrets(), TAG, "secrets");
    // No modem sleep: with it, the robot answers late and drops packets, and
    // a quiet second stops the balance.
    esp_wifi_set_ps(WIFI_PS_NONE);
    if (!join_home()) {
        ESP_RETURN_ON_ERROR(start_ap(), TAG, "own network");
    }
    ESP_LOGI(TAG, "Wi-Fi %s %s, robot at %s (%s.local)", on_home ? "home network" : "own network",
             ssid, ip, HOSTNAME);

    if (mdns_init() == ESP_OK) {
        mdns_hostname_set(HOSTNAME);
        mdns_instance_name_set("BALA2 Fire");
        mdns_service_add(NULL, "_http", "_tcp", 80, NULL, 0);
    }
    return ESP_OK;
}

static bool same_sender(const struct sockaddr_in *a, const struct sockaddr_in *b)
{
    return a->sin_addr.s_addr == b->sin_addr.s_addr && a->sin_port == b->sin_port;
}

static void reply(const struct sockaddr_in *to, const char *text)
{
    sendto(sock, text, strlen(text), 0, (const struct sockaddr *)to, sizeof(*to));
}

static void set_peer(const struct sockaddr_in *from)
{
    portENTER_CRITICAL(&peer_lock);
    peer = *from;
    portEXIT_CRITICAL(&peer_lock);
    last_rx_ms = now_ms();
    have_peer = true;
}

// "key <key>" over UDP: the right key makes this sender the one the robot
// listens to and answers. A wrong key blocks new tries for BAD_KEY_MS, so
// guessing takes forever.
static bool try_key(const struct sockaddr_in *from, const char *given)
{
    static uint32_t bad_at;
    static bool bad;
    const uint32_t now = now_ms();
    if (bad && now - bad_at < BAD_KEY_MS) {
        return false;
    }
    if (!tr_guard_secret_equal(given, strlen(given), password)) {
        bad = true;
        bad_at = now;
        char who[16];
        ESP_LOGW(TAG, "UDP: wrong key from %s", inet_ntoa_r(from->sin_addr, who, sizeof(who)));
        reply(from, "bad key\n");
        return false;
    }
    bad = false;
    if (!have_peer || !same_sender(from, &peer)) {
        char who[16];
        ESP_LOGI(TAG, "UDP: link to %s:%d", inet_ntoa_r(from->sin_addr, who, sizeof(who)),
                 ntohs(from->sin_port));
    }
    set_peer(from);
    reply(from, "ok key\n");
    return true;
}

// Without the key, tell the sender what is missing, at most once a second.
static void ask_for_key(const struct sockaddr_in *from)
{
    static uint32_t asked_at;
    const uint32_t now = now_ms();
    if (now - asked_at >= 1000) {
        asked_at = now;
        reply(from, "need key: send \"key <key on the screen>\" first\n");
    }
}

static void udp_task(void *arg)
{
    const int64_t up_since = esp_timer_get_time();
    char buf[64];
    for (;;) {
        // The link has been up for a while: the new app stays.
        if (on_trial && esp_timer_get_time() - up_since > TRIAL_OK_MS * 1000LL) {
            on_trial = false;
            set_trial(0);
            ESP_LOGI(TAG, "new app accepted");
        }
        if (sock < 0) {
            const int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            struct sockaddr_in addr = {0};
            addr.sin_family = AF_INET;
            addr.sin_port = htons(LINK_UDP_PORT);
            addr.sin_addr.s_addr = htonl(INADDR_ANY);
            // Wake once a second with no packet, for the trial check above.
            const struct timeval wait = {.tv_sec = 1};
            if (s < 0 || bind(s, (struct sockaddr *)&addr, sizeof(addr)) != 0 ||
                setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait)) != 0) {
                if (s >= 0) {
                    close(s);
                }
                vTaskDelay(pdMS_TO_TICKS(1000));
                continue;
            }
            sock = s;
        }
        struct sockaddr_in from;
        socklen_t from_len = sizeof(from);
        const int n = recvfrom(sock, buf, sizeof(buf) - 1, 0, (struct sockaddr *)&from, &from_len);
        if (n <= 0) {
            if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
                vTaskDelay(pdMS_TO_TICKS(100)); // a socket error: do not spin
            }
            continue;
        }
        buf[n] = 0;
#if CONFIG_BALA2_LINK_NEED_KEY
        // Only the sender that gave the key last is heard.
        bool heard = have_peer && same_sender(&from, &peer);
#else
        const bool heard = true; // anyone on the network; answer whoever talked last
#endif
        if (heard) {
            set_peer(&from);
        }
        // A packet can hold several lines.
        char *save = NULL;
        for (char *line = strtok_r(buf, "\r\n", &save); line;
             line = strtok_r(NULL, "\r\n", &save)) {
#if CONFIG_BALA2_LINK_NEED_KEY
            if (strncmp(line, "key ", 4) == 0) {
                heard = try_key(&from, line + 4) || heard;
                continue;
            }
            if (!heard) {
                ask_for_key(&from);
                break;
            }
#endif
            if (cbs.on_command) {
                cbs.on_command(line);
            }
        }
    }
}
// Send an error answer. If the request has a body we did not read (an update
// of 1 MB), return ESP_FAIL: the server then closes the connection at once.
// Left open, the server reads the body as new requests, and that kept core 0
// so busy that the task watchdog restarted the robot (seen on 2026-11-12).
static esp_err_t refuse(httpd_req_t *req, const char *status, const char *text)
{
    httpd_resp_set_status(req, status);
    httpd_resp_sendstr(req, text);
    return req->content_len > 0 ? ESP_FAIL : ESP_OK;
}

// POST /update: write the new app to the other OTA slot, then restart.
static esp_err_t update_handler(httpd_req_t *req)
{
    if (!tr_ota_header_is(req, "X-Token", token)) {
        ESP_LOGW(TAG, "update: wrong or missing X-Token");
        return refuse(req, "401 Unauthorized", "wrong or missing X-Token\n");
    }
    // Say "updating" first, then ask: so the robot cannot start in between.
    updating = true;
    // Never stop a balancing robot for an update: it would fall over.
    if (cbs.can_update && !cbs.can_update()) {
        updating = false;
        return refuse(req, "409 Conflict", "robot is balancing, stop it first\n");
    }
    // Erasing and writing the flash keeps core 0 busy for the whole update
    // (about 15 s), so its idle task does not run for over 1 s and the task
    // watchdog reset the robot (seen twice on 2026-10-31: "IDLE0", with the
    // backtrace in esp_ota_write). Short pauses did not help. The motors are
    // stopped, so the writer stops watching core 0's idle task until it ends.
    // A control task stays watched.
    const char *status;
    const char *problem = tr_ota_write_image(req, true, &status);
    if (problem) {
        updating = false;
        return refuse(req, status, problem);
    }
    set_trial(1); // the new app must show a working link, or the robot comes back here
    httpd_resp_sendstr(req, "ok, restarting\n");
    printf("update: done, restarting\n");
    vTaskDelay(pdMS_TO_TICKS(500));
    esp_restart();
    return ESP_OK;
}

// GET /info: which firmware is running.
static esp_err_t info_handler(httpd_req_t *req)
{
    const esp_app_desc_t *app = esp_app_get_description();
    char text[160];
    snprintf(text, sizeof(text), "%s, built %s %s, running from %s%s, last restart: %s\n",
             app->project_name, app->date, app->time, esp_ota_get_running_partition()->label,
             on_trial ? ", on trial" : "", link_last_restart());
    return httpd_resp_sendstr(req, text);
}

// GET /: the firmware's page, or the info line if it has none.
static esp_err_t page_handler(httpd_req_t *req)
{
    if (!cbs.page) {
        return info_handler(req);
    }
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_send(req, cbs.page, cbs.page_len);
}

// GET /state: the robot's state as JSON. A page asks for it twice a second.
static esp_err_t state_handler(httpd_req_t *req)
{
    static char json[1536]; // one server task, so one request at a time
    cbs.state_json(json, sizeof(json));
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, json);
}

// POST /cmd: one command line, the same ones as over UDP. It needs the key
// in the header "X-Key" (CONFIG_BALA2_LINK_NEED_KEY), or else the header
// X-Bala2. A browser does not let a page from another site add either header
// without asking the robot first, and the Host guard stops DNS rebinding.
static esp_err_t cmd_handler(httpd_req_t *req)
{
    char line[64];
#if CONFIG_BALA2_LINK_NEED_KEY
    if (!tr_ota_header_is(req, "X-Key", password)) {
        ESP_LOGW(TAG, "/cmd: wrong or missing X-Key");
        return refuse(req, "403 Forbidden", "wrong or missing X-Key\n");
    }
#else
    if (httpd_req_get_hdr_value_len(req, "X-Bala2") == 0) {
        return refuse(req, "400 Bad Request", "bad command\n");
    }
#endif
    if (req->content_len == 0 || req->content_len >= sizeof(line)) {
        return refuse(req, "400 Bad Request", "bad command\n");
    }
    const int n = httpd_req_recv(req, line, req->content_len);
    if (n <= 0) {
        return ESP_FAIL; // the phone went away: close the connection
    }
    line[n] = 0;
    line[strcspn(line, "\r\n")] = 0;
    cbs.on_command(line);
    return httpd_resp_sendstr(req, "ok\n");
}

typedef esp_err_t (*handler_fn)(httpd_req_t *req);

// Every handler runs behind this check: the Host header must name the robot
// (bala2.local or its address). A page on another site can point its own
// name at the robot's address (DNS rebinding), but its requests still carry
// its own name, so they stop here. user_ctx points to the real handler.
static esp_err_t guard(httpd_req_t *req)
{
    char mine[sizeof(ip)];
    memcpy(mine, ip, sizeof(mine)); // the Wi-Fi task may write it
    mine[sizeof(mine) - 1] = 0;
    if (!tr_ota_host_is(req, HOSTNAME, mine)) {
        ESP_LOGW(TAG, "%s: 403, Host is not this robot", req->uri);
        return refuse(req, "403 Forbidden", "wrong Host\n");
    }
    const handler_fn real = *(const handler_fn *)req->user_ctx;
    return real(req);
}

static esp_err_t start_http(void)
{
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.core_id = 0; // keep it away from the control loop on core 1
    cfg.recv_wait_timeout = 10;
    // A phone leaves connections open. When all are taken, drop the oldest
    // one, so the page and an update always get in.
    cfg.lru_purge_enable = true;
    httpd_handle_t server;
    ESP_RETURN_ON_ERROR(httpd_start(&server, &cfg), TAG, "http");
    static const struct {
        const char *uri;
        httpd_method_t method;
        handler_fn handler;
    } routes[] = {
        {"/update", HTTP_POST, update_handler}, {"/info", HTTP_GET, info_handler},
        {"/", HTTP_GET, page_handler},          {"/favicon.ico", HTTP_GET, tr_ota_favicon},
        {"/state", HTTP_GET, state_handler},    {"/cmd", HTTP_POST, cmd_handler},
    };
    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); i++) {
        if ((routes[i].handler == state_handler && !cbs.state_json) ||
            (routes[i].handler == cmd_handler && !cbs.on_command)) {
            continue; // the firmware gave nothing for it
        }
        const httpd_uri_t uri = {.uri = routes[i].uri,
                                 .method = routes[i].method,
                                 .handler = guard,
                                 .user_ctx = (void *)&routes[i].handler};
        ESP_RETURN_ON_ERROR(httpd_register_uri_handler(server, &uri), TAG, "%s", uri.uri);
    }
    return ESP_OK;
}

esp_err_t link_start(const link_callbacks_t *cb)
{
    if (cb) {
        cbs = *cb;
    }
    ESP_RETURN_ON_ERROR(start_nvs(), TAG, "nvs");
    ESP_RETURN_ON_ERROR(start_wifi(), TAG, "wifi");
    // printf, not ESP_LOG: the serial port only. Never on the screen.
    printf("update token: %s\n", token);
    ESP_RETURN_ON_ERROR(start_http(), TAG, "web server");
    ESP_RETURN_ON_FALSE(xTaskCreatePinnedToCore(udp_task, "udp", 4096, NULL, 5, NULL, 0) == pdPASS,
                        ESP_ERR_NO_MEM, TAG, "udp task");
    return ESP_OK;
}
