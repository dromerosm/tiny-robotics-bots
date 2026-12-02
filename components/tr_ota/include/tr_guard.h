// tr_guard: two small checks for a robot's web server, with no ESP-IDF code,
// so tests/host can run them on a computer. tr_ota and bala2_link use them.
#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// True if host (the value of a Host header) names this device: <name>.local,
// one of the addresses in ips (NULL or "" entries are skipped), localhost or
// 127.0.0.1. A port and a final dot are allowed ("bala2.local.:80"); the name
// is compared without case. A page on another site that points its own name
// at our address (DNS rebinding) still sends its own name, so it fails here.
// NULL or "" (no Host header, HTTP/1.0) passes: browsers always send one.
bool tr_guard_host_match(const char *host, const char *name, const char *const *ips, size_t n_ips);

// True if given (given_len bytes, not always 0-terminated) is secret. The time
// taken does not depend on how many characters are right. An empty secret
// never matches.
bool tr_guard_secret_equal(const char *given, size_t given_len, const char *secret);

#ifdef __cplusplus
}
#endif
