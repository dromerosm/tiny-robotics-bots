// Small text helpers of the talk, with no ESP-IDF in them, so the host
// tests (tests/host/test_json.c) can run them.
#include "json_text.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

// A JSON string value after "key":, copied into out (escapes stay as they
// are). Enough for our events, as in 04-talk.
bool json_str(const char *msg, const char *key, char *out, size_t size)
{
    char pat[32];
    snprintf(pat, sizeof(pat), "\"%s\":", key);
    const char *p = strstr(msg, pat);
    if (!p) {
        return false;
    }
    p += strlen(pat);
    while (*p == ' ') {
        p++;
    }
    if (*p++ != '"') {
        return false;
    }
    // Undo the escapes: \" \\ \/ \n \t, and \uXXXX to UTF-8 (surrogate
    // pairs, as emoji, become '?').
    size_t n = 0;
    while (*p && *p != '"' && n + 4 < size) {
        if (*p != '\\') {
            out[n++] = *p++;
            continue;
        }
        p++;
        const char e = *p ? *p++ : 0;
        if (e == 'u') {
            unsigned cp = 0;
            int i = 0;
            for (; i < 4 && isxdigit((unsigned char)p[i]); i++) {
                cp = cp << 4 | (unsigned)(isdigit((unsigned char)p[i])
                                              ? p[i] - '0'
                                              : (tolower((unsigned char)p[i]) - 'a' + 10));
            }
            p += i;
            if (cp >= 0xD800 && cp <= 0xDFFF) {
                out[n++] = '?';
                if (cp <= 0xDBFF && p[0] == '\\' && p[1] == 'u') {
                    p += strnlen(p, 6); // skip the low half too
                }
            } else if (cp < 0x80) {
                out[n++] = (char)cp;
            } else if (cp < 0x800) {
                out[n++] = (char)(0xC0 | cp >> 6);
                out[n++] = (char)(0x80 | (cp & 0x3F));
            } else {
                out[n++] = (char)(0xE0 | cp >> 12);
                out[n++] = (char)(0x80 | (cp >> 6 & 0x3F));
                out[n++] = (char)(0x80 | (cp & 0x3F));
            }
        } else {
            out[n++] = e == 'n' || e == 't' ? ' ' : e ? e : ' ';
        }
    }
    out[n] = 0;
    return true;
}

bool voice_name_ok(const char *name, size_t size)
{
    const size_t n = strlen(name);
    return n > 0 && n < size && strspn(name, "abcdefghijklmnopqrstuvwxyz") == n;
}
