// Host unit tests for tr_remote's replay check. Run with scripts/test-host.sh.
// The source is included, so the script needs no entry.
#include <stdio.h>
#include "../../components/tr_remote/replay.c"

static int failures = 0;

#define CHECK(cond, msg)                                                                           \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            printf("  FAIL: %s (line %d)\n", msg, __LINE__);                                       \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

static void test_in_order(void)
{
    tr_replay_t r;
    tr_replay_init(&r, 0);
    CHECK(tr_replay_check(&r, 1, 0) == TR_REPLAY_NEW_EPOCH, "first epoch is new");
    CHECK(tr_replay_check(&r, 1, 1) == TR_REPLAY_OK, "next seq");
    CHECK(tr_replay_check(&r, 1, 5) == TR_REPLAY_OK, "a gap (lost messages) is fine");
    CHECK(tr_replay_check(&r, 1, 65535) == TR_REPLAY_OK, "the last seq of an epoch");
}

static void test_replays(void)
{
    tr_replay_t r;
    tr_replay_init(&r, 0);
    tr_replay_check(&r, 3, 10);
    CHECK(tr_replay_check(&r, 3, 10) == TR_REPLAY_DROP, "the same message twice");
    CHECK(tr_replay_check(&r, 3, 9) == TR_REPLAY_DROP, "an older seq");
    CHECK(tr_replay_check(&r, 2, 500) == TR_REPLAY_DROP, "an older epoch, higher seq");
    CHECK(tr_replay_check(&r, 0, 11) == TR_REPLAY_DROP, "epoch 0 (not stamped)");
    CHECK(tr_replay_check(&r, 3, 11) == TR_REPLAY_OK, "still takes the next one");
}

static void test_stick_reboot(void)
{
    tr_replay_t r;
    tr_replay_init(&r, 0);
    tr_replay_check(&r, 4, 3000);
    CHECK(tr_replay_check(&r, 5, 0) == TR_REPLAY_NEW_EPOCH, "a rebooted stick starts at seq 0");
    CHECK(tr_replay_check(&r, 4, 3001) == TR_REPLAY_DROP, "the old boot's messages are refused");
    CHECK(tr_replay_check(&r, 5, 1) == TR_REPLAY_OK, "the new boot goes on");
}

static void test_robot_reboot(void)
{
    tr_replay_t r;
    tr_replay_init(&r, 7); // epoch 7 was saved in flash
    CHECK(tr_replay_check(&r, 6, 9999) == TR_REPLAY_DROP, "an older epoch after the reboot");
    CHECK(tr_replay_check(&r, 7, 40) == TR_REPLAY_OK, "the saved epoch: first seq is taken");
    CHECK(tr_replay_check(&r, 7, 39) == TR_REPLAY_DROP, "then older ones are refused");
    CHECK(tr_replay_check(&r, 8, 0) == TR_REPLAY_NEW_EPOCH, "a newer epoch is saved");
}

int main(void)
{
    test_in_order();
    test_replays();
    test_stick_reboot();
    test_robot_reboot();
    if (failures) {
        printf("test_replay: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_replay: all passed\n");
    return 0;
}
