// crash: the last panic, kept across the restart, for GET /video. The board
// has no USB here and no core dump partition (the table changes only by USB).
#pragma once

#include <stddef.h>

// The last panic as text (empty if the last restart was not a panic).
void crash_text(char *text, size_t size);

// Why we restart on purpose (esp_restart), kept across it: crash_text() shows it after a software
// restart.
void crash_note(const char *why);
