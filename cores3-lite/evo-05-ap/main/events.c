// events: one numbered history of what happened on the board. See events.h.
#include "events.h"

#include <string.h>
#include "ap.h"
#include "bootloader_random.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "lwip/sockets.h"

#define N_EVENTS 64

static event_t ring[N_EVENTS];
static uint32_t next_n = 1; // the number of the next event
static uint32_t boot_id;
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;

// ESP-IDF reports the TLS error code in an event of its own, with no
// connection in it, from another task: it can come just before or just after
// the failed handshake is recorded. Each failed handshake sends exactly one
// code. So codes are kept apart, with their time, and a failure gets a code
// when the history is read, only if it is the one failure and the code is the
// one code within PAIR_MS of it. When two handshakes fail close together,
// both codes stay unknown: better no code than one on the wrong connection.
#define PAIR_MS 1000
// Each failed handshake sends one code, so the ring of codes is as long as
// the history: a code stays as long as its failure can still be read.
#define N_CODES N_EVENTS
static struct {
    uint32_t ms;
    int32_t code;
} codes[N_CODES];
static uint32_t n_codes;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

void events_init(void)
{
    // The radio is still off, so turn on the hardware entropy source: without
    // it, esp_random() would give the same number on every boot.
    bootloader_random_enable();
    boot_id = esp_random();
    bootloader_random_disable();
}

uint32_t events_boot_id(void)
{
    return boot_id;
}

uint32_t events_add(event_t *e)
{
    e->uptime_ms = now_ms();
    e->profile = (uint8_t)ap_active_profile();
    taskENTER_CRITICAL(&mux);
    e->n = next_n++;
    ring[e->n % N_EVENTS] = *e;
    taskEXIT_CRITICAL(&mux);
    return e->n;
}

void events_tls_code(int32_t code)
{
    taskENTER_CRITICAL(&mux);
    codes[n_codes % N_CODES].ms = now_ms();
    codes[n_codes % N_CODES].code = code;
    n_codes++;
    taskEXIT_CRITICAL(&mux);
}

static bool near(uint32_t a, uint32_t b)
{
    return a - b < PAIR_MS || b - a < PAIR_MS;
}

// The code of the failed handshake ring[n], or 0 if it is not sure. Call
// with mux held.
static int32_t code_of(uint32_t n, uint32_t first)
{
    const uint32_t t = ring[n % N_EVENTS].uptime_ms;
    if (near(t, ring[first % N_EVENTS].uptime_ms) && first > 1) {
        return 0; // an older failure next to it may be gone from the ring
    }
    int failures = 0;
    for (uint32_t i = first; i < next_n; i++) {
        const event_t *e = &ring[i % N_EVENTS];
        failures += e->kind == EV_TLS_FAIL && near(e->uptime_ms, t);
    }
    int found = 0;
    int32_t code = 0;
    const uint32_t kept = n_codes < N_CODES ? n_codes : N_CODES;
    for (uint32_t i = n_codes - kept; i < n_codes; i++) {
        if (near(codes[i % N_CODES].ms, t)) {
            found++;
            code = codes[i % N_CODES].code;
        }
    }
    return failures == 1 && found == 1 ? code : 0;
}

int events_read(uint32_t since, event_t *out, int max, uint32_t *oldest, uint32_t *newest)
{
    taskENTER_CRITICAL(&mux);
    const uint32_t last = next_n - 1;
    const uint32_t first = last >= N_EVENTS ? last - N_EVENTS + 1 : (last ? 1 : 0);
    *oldest = first;
    *newest = last;
    uint32_t n = since + 1 > first ? since + 1 : first;
    int count = 0;
    for (; first && n <= last && count < max; n++) {
        out[count] = ring[n % N_EVENTS];
        if (out[count].kind == EV_TLS_FAIL) {
            out[count].code = code_of(n, first);
        }
        count++;
    }
    taskEXIT_CRITICAL(&mux);
    return count;
}

event_if_t events_ingress(uint32_t local_ip)
{
    if (!local_ip) {
        return EV_IF_NONE;
    }
    return local_ip == ap_ip() ? EV_IF_LAB : EV_IF_HOME;
}

// An IPv4 address from a socket address, also on a dual-stack socket.
static void addr_of(const struct sockaddr_storage *a, uint32_t *ip, uint16_t *port)
{
    if (a->ss_family == AF_INET) {
        const struct sockaddr_in *a4 = (const struct sockaddr_in *)a;
        *ip = a4->sin_addr.s_addr;
        *port = ntohs(a4->sin_port);
    } else if (a->ss_family == AF_INET6) {
        const struct sockaddr_in6 *a6 = (const struct sockaddr_in6 *)a;
        if (!a6->sin6_addr.un.u32_addr[0] && !a6->sin6_addr.un.u32_addr[1] &&
            a6->sin6_addr.un.u32_addr[2] == PP_HTONL(0xFFFF)) {
            *ip = a6->sin6_addr.un.u32_addr[3]; // ::ffff:a.b.c.d
        }
        *port = ntohs(a6->sin6_port);
    }
}

void events_from_socket(int fd, event_t *e)
{
    struct sockaddr_storage a;
    socklen_t len = sizeof(a);
    if (getpeername(fd, (struct sockaddr *)&a, &len) == 0) {
        addr_of(&a, &e->peer_ip, &e->peer_port);
    }
    len = sizeof(a);
    if (getsockname(fd, (struct sockaddr *)&a, &len) == 0) {
        addr_of(&a, &e->local_ip, &e->local_port);
    }
    e->proto = 6; // TCP
    e->ingress = events_ingress(e->local_ip);
}
