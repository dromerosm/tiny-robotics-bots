// The lab client: joins the CoreS3 Lite's lab network (cores3-lite/evo-05-ap)
// and checks each security profile. See lab.c.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "labtab.h"

#define LAB_ALL      (-2) // a test over every profile; LAB_AUTO and profile indexes in labtab.h
#define LAB_TLS_TEST (-3) // auto join, then the four TLS cases
#define LAB_NEG_TEST (-4) // joins that should fail (labtab.h, lab_neg_case_t)

#ifndef LAB_TLS
#define LAB_TLS 0 // 1 when the lab's certificates are embedded (main/CMakeLists.txt)
#endif

typedef struct {
    bool busy;          // a test runs now
    int test;           // the test that runs now, or ran last
    int step, steps;    // which profile now, of how many
    int ok;             // passes so far in this test
    int64_t started_ms; // when the test began
    lab_result_t last;  // the last try
    bool has_run;       // a test over every profile has finished
    int run_ok, run_n;  // its passes, of how many profiles
    bool can_run;       // the AP token is set, so the stick can switch profiles
    char note[40];      // what the stick does now, or how the test ended
} lab_state_t;

// Start the task and the web pages. Call before tr_ota_start().
esp_err_t lab_start(void);
// Start a test, if none runs: LAB_AUTO joins as the access point is now;
// LAB_TLS_TEST does the same, then the TLS cases (needs LAB_TLS);
// a profile index, LAB_ALL or LAB_NEG_TEST switches the access point first (needs the AP
// token), and puts it back on its old profile at the end.
#define LAB_PROBE_TEST (-5)
bool lab_test(int which);
// "all", "auto", "tls", "neg" or the profile's key.
const char *lab_test_name(int which);
void lab_get(lab_state_t *out);
// A copy of the rows, one per profile. Returns how many.
int lab_rows(lab_result_t *out, int max);
// A copy of the TLS results, one per case. Returns how many.
int lab_tls_rows(lab_tls_result_t *out, int max);
// A copy of the negative results, one per case. Returns how many.
int lab_neg_rows(lab_result_t *out, int max);
// For the screen: called when something changes.
void lab_on_change(void (*fn)(void));
