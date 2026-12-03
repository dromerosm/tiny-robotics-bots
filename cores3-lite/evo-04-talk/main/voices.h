// voices: the GPT-Live voices (gpt-live-1.1) the Settings app offers. The
// Worker (workers/talk-key) has the same list and takes no other name.
#pragma once

typedef struct {
    const char *name;
    const char *about; // language, accent and voice, or "" when the docs say nothing
} voice_t;

extern const voice_t voices[];
extern const int voices_n;

// The index of name in voices[], or 0 (vesper) if it is not there.
int voices_find(const char *name);
