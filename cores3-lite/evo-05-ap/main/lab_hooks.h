// lab_hooks: the lwIP IPv4 input hook for the lab network (see firewall.c).
// IPv6 uses ESP-IDF's own hook, lwip_hook_ip6_input, which firewall.c replaces. lwIP
// includes this file through ESP_IDF_LWIP_HOOK_FILENAME (main/CMakeLists.txt).
#pragma once

struct pbuf;
struct netif;

int lab_ip4_input(struct pbuf *p, struct netif *inp);

#define LWIP_HOOK_IP4_INPUT(p, inp) lab_ip4_input((p), (inp))
