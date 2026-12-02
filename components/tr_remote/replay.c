// The replay check of tr_remote. See replay.h.
#include "replay.h"

void tr_replay_init(tr_replay_t *r, uint32_t saved_epoch)
{
    r->epoch = saved_epoch;
    r->seq = 0;
    r->have_seq = false;
}

tr_replay_result_t tr_replay_check(tr_replay_t *r, uint32_t epoch, uint16_t seq)
{
    if (epoch == 0 || epoch < r->epoch) {
        return TR_REPLAY_DROP;
    }
    if (epoch > r->epoch) {
        r->epoch = epoch;
        r->seq = seq;
        r->have_seq = true;
        return TR_REPLAY_NEW_EPOCH;
    }
    // The same epoch. The stick never wraps seq inside an epoch, so a plain
    // "greater than" is right. After a robot reboot the first message of the
    // saved epoch is taken as it comes (there is no last seq to compare).
    if (r->have_seq && seq <= r->seq) {
        return TR_REPLAY_DROP;
    }
    r->seq = seq;
    r->have_seq = true;
    return TR_REPLAY_OK;
}
