#pragma once
#include <stdbool.h>
#include <stddef.h>

// A JSON string value after "key":, copied into out, at most size - 1
// bytes and always ended (a long value is cut a few bytes early). The
// escaped quote, backslash and slash become the character; newline and tab
// escapes a space; a u-escape UTF-8 (a surrogate pair, as an emoji, becomes
// '?'). False if the key is missing or its value is not a string; out is
// then not touched.
bool json_str(const char *msg, const char *key, char *out, size_t size);

// A voice name for the Worker's URL: 1 to size - 1 lowercase letters.
bool voice_name_ok(const char *name, size_t size);
