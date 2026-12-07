// firewall: keeps the lab network and the home network apart.
//
// There is no routing between the two (CONFIG_LWIP_IP_FORWARD=n), but lwIP
// takes a packet for any of the board's addresses, whatever interface it
// came in on. A lab client could then reach the board's home address (and
// tr_ota's web server) by sending to it through the AP. So, before lwIP looks
// at a packet:
//
// - From the lab, only these get through: ping, DHCP and TCP to the lab
//   pages (LAB_PORT, and HTTPS on 443 and 8443), and only to the AP's own address (or broadcast,
//   for DHCP). No IPv6 at all: the lab network has none.
// - From home, a packet must be for the home address (strong host): the AP's
//   address is not reachable from home.
#include "firewall.h"

#include <stdbool.h>
#include "lwip/ip4_addr.h"
#include "lwip/ip_addr.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/prot/ip.h"
#include "lwip/prot/ip4.h"
#include "ap.h"
#include "events.h"
#include "lab_hooks.h"

static struct netif *volatile lab;
static volatile firewall_counts_t counts;

void firewall_set_lab(void *netif)
{
    lab = netif;
}

void firewall_counts(firewall_counts_t *out)
{
    out->lab_v4 = counts.lab_v4;
    out->lab_v6 = counts.lab_v6;
    out->home_v4 = counts.home_v4;
}

// The last packets dropped from the lab, to see why something is blocked.
#define N_LAST 8
static firewall_drop_t last[N_LAST];
static volatile uint32_t last_count;

static void remember(const struct pbuf *p)
{
    if (p->len < IP_HLEN) {
        return;
    }
    const struct ip_hdr *h = (const struct ip_hdr *)p->payload;
    firewall_drop_t d = {.src = h->src.addr, .dst = h->dest.addr, .proto = IPH_PROTO(h)};
    d.offset = lwip_ntohs(IPH_OFFSET(h));
    const uint16_t hlen = IPH_HL_BYTES(h);
    d.len = p->len;
    d.tot_len = p->tot_len;
    if (p->len >= hlen + 4) {
        const uint8_t *ports = (const uint8_t *)p->payload + hlen;
        d.dport = (uint16_t)(ports[2] << 8 | ports[3]);
    }
    last[last_count % N_LAST] = d;
    last_count++;
}

int firewall_last_drops(firewall_drop_t *out, int max)
{
    const uint32_t total = last_count;
    int n = total < N_LAST ? (int)total : N_LAST;
    n = n < max ? n : max;
    for (int i = 0; i < n; i++) {
        out[i] = last[(total - n + i) % N_LAST];
    }
    return n;
}

// A dropped TCP connection attempt (SYN without ACK) goes into the event
// history. Other drops (mDNS, IPv6, retries) are only counted, or they would
// push the useful events out.
static void note_syn(const struct pbuf *p, event_if_t ingress)
{
    if (p->len < IP_HLEN) {
        return;
    }
    const struct ip_hdr *h = (const struct ip_hdr *)p->payload;
    const uint16_t hlen = IPH_HL_BYTES(h);
    if (IPH_PROTO(h) != IP_PROTO_TCP || (IPH_OFFSET(h) & PP_HTONS(IP_OFFMASK)) ||
        p->len < hlen + 14) {
        return;
    }
    const uint8_t *tcp = (const uint8_t *)p->payload + hlen;
    const uint8_t flags = tcp[13];
    if (!(flags & 0x02) || (flags & 0x10)) {
        return;
    }
    event_t e = {
        .kind = EV_DROP,
        .ingress = ingress,
        .proto = IP_PROTO_TCP,
        .peer_ip = h->src.addr,
        .local_ip = h->dest.addr,
        .peer_port = (uint16_t)(tcp[0] << 8 | tcp[1]),
        .local_port = (uint16_t)(tcp[2] << 8 | tcp[3]),
    };
    events_add(&e);
}

static int drop(struct pbuf *p, volatile uint32_t *count)
{
    if (count == &counts.lab_v4) {
        remember(p);
        note_syn(p, EV_IF_LAB);
    } else if (count == &counts.home_v4) {
        note_syn(p, EV_IF_HOME);
    }
    (*count)++;
    pbuf_free(p);
    return 1; // eaten: lwIP stops here
}

// A DHCP discover or request from the lab: tell ap.c the client's MAC and
// the name it sent in option 12, if any. The DHCP server's own event can
// carry a name left from another client (see ap.c).
static void note_dhcp(const struct pbuf *p, uint16_t hlen)
{
    const uint8_t *b = (const uint8_t *)p->payload + hlen + 8; // after UDP
    const uint8_t *end = (const uint8_t *)p->payload + p->len;
    if (b + 240 > end || b[0] != 1 || b[1] != 1 || b[2] != 6 || b[236] != 0x63 || b[237] != 0x82 ||
        b[238] != 0x53 || b[239] != 0x63) {
        return; // not a BOOTP request from an Ethernet-like MAC, or cut short
    }
    int type = 0;
    const char *name = NULL;
    size_t name_len = 0;
    for (const uint8_t *o = b + 240; o < end && *o != 255;) {
        if (*o == 0) { // padding
            o++;
            continue;
        }
        if (o + 2 > end || o + 2 + o[1] > end) {
            return; // an option runs past the buffer: do not guess
        }
        if (o[0] == 53 && o[1] >= 1) {
            type = o[2];
        } else if (o[0] == 12) {
            name = (const char *)o + 2;
            name_len = o[1];
        }
        o += 2 + o[1];
    }
    if (type == 1 || type == 3) {
        ap_dhcp_seen(b + 28, name ? name : "", name_len);
    }
}

// What the lab may send to the AP's address.
static bool lab_allowed(const struct pbuf *p, const struct ip_hdr *h, bool broadcast)
{
    const uint8_t proto = IPH_PROTO(h);
    if (IPH_OFFSET(h) & PP_HTONS(IP_OFFMASK | IP_MF)) {
        return false; // no fragments: the ports would be in the first one only
    }
    if (proto == IP_PROTO_ICMP) {
        return !broadcast;
    }
    const uint16_t hlen = IPH_HL_BYTES(h);
    if (p->len < hlen + 4) {
        return false;
    }
    const uint8_t *ports = (const uint8_t *)p->payload + hlen;
    const uint16_t dport = (uint16_t)(ports[2] << 8 | ports[3]);
    if (proto == IP_PROTO_UDP) {
        if (dport == 67) {
            note_dhcp(p, hlen);
        }
        return dport == 67; // the DHCP server
    }
    if (proto == IP_PROTO_TCP) {
        return (dport == LAB_PORT || dport == 443 || dport == 8443) && !broadcast;
    }
    return false;
}

int lab_ip4_input(struct pbuf *p, struct netif *inp)
{
    if (p->len < IP_HLEN) {
        return 0; // lwIP drops it
    }
    const struct ip_hdr *h = (const struct ip_hdr *)p->payload;
    ip4_addr_t dest;
    ip4_addr_copy(dest, h->dest);
    const ip4_addr_t *mine = netif_ip4_addr(inp);
    const bool broadcast = ip4_addr_isbroadcast(&dest, inp);

    if (inp == lab) {
        if (!ip4_addr_eq(&dest, mine) && !broadcast) {
            return drop(p, &counts.lab_v4);
        }
        return lab_allowed(p, h, broadcast) ? 0 : drop(p, &counts.lab_v4);
    }
    // Home (and loopback). With no address yet (DHCP) everything goes on.
    if (ip4_addr_isany_val(*mine) || broadcast || ip4_addr_ismulticast(&dest) ||
        ip4_addr_eq(&dest, mine)) {
        return 0;
    }
    return drop(p, &counts.home_v4);
}

// ESP-IDF's IPv6 hook (CONFIG_LWIP_HOOK_IP6_INPUT_DEFAULT) is weak: this one
// takes its place. It does the same (no link-local address, no IPv6) and
// counts what comes from the lab, which never has IPv6.
int lwip_hook_ip6_input(struct pbuf *p, struct netif *inp)
{
    if (inp == lab) {
        return drop(p, &counts.lab_v6);
    }
    if (ip6_addr_isany(ip_2_ip6(&inp->ip6_addr[0]))) {
        pbuf_free(p);
        return 1;
    }
    return 0;
}
