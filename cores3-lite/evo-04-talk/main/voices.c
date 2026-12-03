// voices: see voices.h. The names and what they are come from OpenAI's docs
// for gpt-live-1.1 (the API reference and the "Voice options" table of the
// live conversations guide, read on 2026-12-03). Spanish voices first, then
// vesper (the old default), then the rest in the docs' order.
#include "voices.h"
#include <string.h>

const voice_t voices[] = {
    {"vesper", "English, British, male"},
    {"destello", "Spanish, Mexican, male"},
    {"luciernaga", "Spanish, Mexican, female"},
    {"compas", "Spanish, Argentine, male"},
    {"hornero", "Spanish, Argentine, male"},
    {"calandria", "Spanish, Argentine, female"},
    {"marin", "The API's default"},
    {"cedar", ""},
    {"alloy", ""},
    {"ash", ""},
    {"ballad", ""},
    {"coral", ""},
    {"echo", ""},
    {"sage", ""},
    {"shimmer", ""},
    {"verse", ""},
    {"meridian", "English, N. American, male"},
    {"gleam", "English, N. American, female"},
    {"halo", "English, British, female"},
    {"stone", "English, Irish, male"},
    {"willow", "English, Irish, female"},
    {"ripple", "English, Australian, male"},
    {"pearl", "English, Australian, female"},
    {"quartz", "English, Australian, female, synthetic"},
    {"cinder", "English, Southern US, male, synthetic"},
    {"delta", "English, Southern US, female, synthetic"},
    {"beacon", "English, Filipino, male, synthetic"},
    {"tempo", "Portuguese, Brazilian, male"},
    {"bossa", "Portuguese, Brazilian, female"},
    {"sillage", "French, male"},
    {"brise", "French, female"},
    {"flitz", "German, male"},
    {"nuri", "German, female"},
    {"juni", "German, female"},
    {"nira", "Hindi, female"},
    {"shida", "Japanese, male"},
    {"harema", "Japanese, female"},
    {"noeul", "Korean, female"},
};
const int voices_n = sizeof(voices) / sizeof(voices[0]);

int voices_find(const char *name)
{
    for (int i = 0; i < voices_n; i++) {
        if (strcmp(voices[i].name, name) == 0) {
            return i;
        }
    }
    return 0;
}
