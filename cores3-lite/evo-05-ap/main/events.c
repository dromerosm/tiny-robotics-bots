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

// ESP-IDF reports the TLS error code in an event, on another task, and it
// can come just before or just after the failed handshake is recorded.
static int32_t pending_code;
static uint32_t pending_ms;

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
    if (e->kind == EV_TLS_FAIL && !e->code && pending_code && e->uptime_ms - pending_ms < 1000) {
        e->code = pending_code;
        pending_code = 0;
    }
    e->n = next_n++;
    ring[e->n % N_EVENTS] = *e;
    taskEXIT_CRITICAL(&mux);
    return e->n;
}

void events_tls_code(int32_t code)
{
    const uint32_t t = now_ms();
    taskENTER_CRITICAL(&mux);
    // The newest failed handshake, if it is recent and still has no code.
    bool done = false;
    for (uint32_t n = next_n - 1; n > 0 && n + N_EVENTS >= next_n && !done; n--) {
        event_t *e = &ring[n % N_EVENTS];
        if (e->kind == EV_TLS_FAIL) {
            if (!e->code && t - e->uptime_ms < 1000) {
                e->code = code;
                done = true;
            }
            break;
        }
    }
    if (!done) {
        pending_code = code;
        pending_ms = t;
    }
    taskEXIT_CRITICAL(&mux);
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
        out[count++] = ring[n % N_EVENTS];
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
