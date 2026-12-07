// firewall: keeps the lab network and the home network apart. See firewall.c.
#pragma once

#include <stdint.h>

// The lab page (lab.c). With HTTPS on 443 and 8443 (tls.c), the only TCP
// ports open to the lab.
#define LAB_PORT 8080

// The lab network's interface (a struct netif *). Until it is set, nothing
// counts as lab traffic.
void firewall_set_lab(void *netif);

typedef struct {
    uint32_t lab_v4;  // IPv4 from the lab that is not ping, DHCP or the lab page
    uint32_t lab_v6;  // all IPv6 from the lab
    uint32_t home_v4; // IPv4 from home for an address that is not the home one
} firewall_counts_t;
void firewall_counts(firewall_counts_t *counts);

// The last IPv4 packets dropped from the lab, oldest first (for GET /ap).
typedef struct {
    uint32_t src, dst; // network byte order
    uint8_t proto;
    uint16_t dport;  // 0 if there is none
    uint16_t offset; // flags and fragment offset, host order
    uint16_t len, tot_len;
} firewall_drop_t;
int firewall_last_drops(firewall_drop_t *out, int max);
