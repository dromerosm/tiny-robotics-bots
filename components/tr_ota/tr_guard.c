// tr_guard: see include/tr_guard.h. Plain C, no ESP-IDF.
#include "include/tr_guard.h" // by path, so tests/host can build this file alone

#include <ctype.h>
#include <string.h>

static bool same_text_nocase(const char *a, size_t a_len, const char *b)
{
    const size_t b_len = strlen(b);
    if (a_len != b_len) {
        return false;
    }
    for (size_t i = 0; i < a_len; i++) {
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) {
            return false;
        }
    }
    return true;
}

bool tr_guard_host_match(const char *host, const char *name, const char *const *ips, size_t n_ips)
{
    if (!host || !host[0]) {
        return true;
    }
    size_t len = strlen(host);
    // Drop the port, but not inside an IPv6 address ("[fe80::1]:80" never
    // matches: we do not list IPv6 addresses).
    if (host[0] != '[') {
        const char *colon = strrchr(host, ':');
        if (colon) {
            len = (size_t)(colon - host);
        }
    }
    if (len && host[len - 1] == '.') {
        len--; // "bala2.local." is the same name
    }
    if (len == 0) {
        return false;
    }
    if (name && name[0]) {
        const size_t name_len = strlen(name);
        if (len == name_len + 6 && same_text_nocase(host, name_len, name) &&
            same_text_nocase(host + name_len, 6, ".local")) {
            return true;
        }
    }
    if (same_text_nocase(host, len, "localhost") || same_text_nocase(host, len, "127.0.0.1")) {
        return true;
    }
    for (size_t i = 0; i < n_ips; i++) {
        if (ips && ips[i] && ips[i][0] && same_text_nocase(host, len, ips[i])) {
            return true;
        }
    }
    return false;
}

bool tr_guard_secret_equal(const char *given, size_t given_len, const char *secret)
{
    const size_t len = secret ? strlen(secret) : 0;
    if (len == 0 || !given || given_len != len) {
        return false;
    }
    unsigned char diff = 0;
    for (size_t i = 0; i < len; i++) {
        diff |= (unsigned char)(given[i] ^ secret[i]);
    }
    return diff == 0;
}
