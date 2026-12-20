// Host unit tests for evo-06-video's json_str() and voice_name_ok(), which
// read OpenAI's events and check the voice name sent to the Worker. Run with
// scripts/test-host.sh. The source is included, so the script needs no entry.
#include <stdio.h>
#include <string.h>
#include "../../cores3-lite/evo-06-video/main/json_text.c"

static int failures = 0;

#define CHECK(cond, msg)                                                                           \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            printf("  FAIL: %s (line %d)\n", msg, __LINE__);                                       \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

static bool get(const char *msg, const char *key, char *out, size_t size, const char *want)
{
    return json_str(msg, key, out, size) && strcmp(out, want) == 0;
}

static void test_values(void)
{
    char t[64];
    CHECK(get("{\"type\":\"session.started\"}", "type", t, sizeof(t), "session.started"),
          "a plain value");
    CHECK(get("{\"type\": \"x\"}", "type", t, sizeof(t), "x"), "a space after the colon");
    CHECK(get("{\"delta\":\"a \\\"b\\\" c\\\\d\\/e\"}", "delta", t, sizeof(t), "a \"b\" c\\d/e"),
          "quote, backslash and slash escapes");
    CHECK(get("{\"delta\":\"a\\nb\\tc\"}", "delta", t, sizeof(t), "a b c"),
          "newline and tab become spaces");
    CHECK(get("{\"delta\":\"\\u00e9\\u00F1\"}", "delta", t, sizeof(t), "\xc3\xa9\xc3\xb1"),
          "\\u to two-byte UTF-8, any case");
    CHECK(get("{\"delta\":\"\\u20ac\"}", "delta", t, sizeof(t), "\xe2\x82\xac"),
          "\\u to three-byte UTF-8");
    CHECK(get("{\"delta\":\"a\\ud83d\\ude00b\"}", "delta", t, sizeof(t), "a?b"),
          "a surrogate pair becomes one '?'");
    CHECK(get("{\"delta\":\"España\"}", "delta", t, sizeof(t), "España"), "raw UTF-8 stays");
    CHECK(get("{\"delta\":\"\"}", "delta", t, sizeof(t), ""), "an empty value");
}

static void test_misses(void)
{
    char t[16] = "untouched";
    CHECK(!json_str("{\"type\":\"x\"}", "message", t, sizeof(t)), "a missing key");
    CHECK(strcmp(t, "untouched") == 0, "out not touched when the key is missing");
    CHECK(!json_str("{\"seconds\":12}", "seconds", t, sizeof(t)), "a number is not a string");
    CHECK(strcmp(t, "untouched") == 0, "out not touched when the value is not a string");
    CHECK(!json_str("", "type", t, sizeof(t)), "an empty message");
}

static void test_bounds(void)
{
    char t[8];
    memset(t, 'X', sizeof(t));
    CHECK(json_str("{\"delta\":\"abcdefghijklmnop\"}", "delta", t, sizeof(t)), "a long value");
    CHECK(strlen(t) < sizeof(t), "a long value is cut and ended inside out");
    CHECK(strncmp(t, "abc", 3) == 0, "a long value keeps its start");
    char u[8];
    CHECK(json_str("{\"delta\":\"\\u20ac\\u20ac\\u20ac\"}", "delta", u, sizeof(u)), "long escapes");
    CHECK(strlen(u) < sizeof(u), "escapes never write past out");
    CHECK(json_str("{\"delta\":\"ab\\", "delta", t, sizeof(t)), "a backslash at the very end");
    CHECK(strlen(t) < sizeof(t), "a cut message stays inside out");
}

static void test_voice(void)
{
    CHECK(voice_name_ok("senda", 24), "a voice name");
    CHECK(!voice_name_ok("", 24), "empty");
    CHECK(!voice_name_ok("Senda", 24), "uppercase");
    CHECK(!voice_name_ok("a&b=c", 24), "query characters");
    CHECK(!voice_name_ok("a/b", 24), "a slash");
    CHECK(!voice_name_ok("abcdefghijklmnopqrstuvwx", 24), "too long for the buffer");
    CHECK(voice_name_ok("abcdefghijklmnopqrstuvw", 24), "the longest that fits");
}

int main(void)
{
    test_values();
    test_misses();
    test_bounds();
    test_voice();
    if (failures) {
        printf("test_json: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_json: all passed\n");
    return 0;
}
