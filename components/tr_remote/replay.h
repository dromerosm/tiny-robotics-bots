// The replay check of tr_remote, in plain C so tests/host can run it.
//
// Each message carries an epoch and a seq. The stick raises its epoch at each
// boot and whenever seq would wrap, and keeps it in flash, so (epoch, seq)
// only grows. The robot takes a message only if it is newer than the last one
// it took, and keeps the epoch in flash too: after a reboot of either side,
// an old recorded message is still refused.
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t epoch;  // the newest epoch seen (or saved in flash)
    uint16_t seq;    // the last seq taken in that epoch
    bool have_seq;   // false after a boot: the first seq of the saved epoch is taken
} tr_replay_t;

typedef enum {
    TR_REPLAY_DROP = 0,  // old or repeated: refuse it
    TR_REPLAY_OK,        // newer, same epoch
    TR_REPLAY_NEW_EPOCH, // newer epoch: take it, and save the epoch in flash
} tr_replay_result_t;

// saved_epoch: the epoch kept in flash, or 0.
void tr_replay_init(tr_replay_t *r, uint32_t saved_epoch);

// Check a message and, if it is taken, remember it. Epoch 0 is never taken: a
// stick that does not stamp its messages (tr_remote_stamp) sends 0.
tr_replay_result_t tr_replay_check(tr_replay_t *r, uint32_t epoch, uint16_t seq);
