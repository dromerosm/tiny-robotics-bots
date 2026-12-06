// firewall: keeps the lab network and the home network apart. See firewall.c.
#pragma once

#include <stdint.h>

#define LAB_PORT 8080 // the lab page (lab.c), the only TCP port open to the lab

// The lab network's interface (a struct netif *). Until it is set, nothing
// counts as lab traffic.
void firewall_set_lab(void *netif);

typedef struct {
    uint32_t lab_v4;  // IPv4 from the lab that is not ping, DHCP or the lab page
    uint32_t lab_v6;  // all IPv6 from the lab
    uint32_t home_v4; // IPv4 from home for an address that is not the home one
} firewall_counts_t;
void firewall_counts(firewall_counts_t *counts);
