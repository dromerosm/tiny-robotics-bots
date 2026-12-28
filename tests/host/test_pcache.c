// Host tests for cores3-lite/evo-07-kitchen's pcache.c: which photos the
// board keeps in memory around the one on the screen.
#include <stdbool.h>
#include <stdio.h>
#include "../../cores3-lite/evo-07-kitchen/main/pcache.h"

static int failures;
#define CHECK(c)                                                                                   \
    do {                                                                                           \
        if (!(c)) {                                                                                \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                    \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

#define SLOTS_MAX 16

static bool holds(const int *held, int slots, int index)
{
    for (int i = 0; i < slots; i++) {
        if (held[i] == index) {
            return true;
        }
    }
    return false;
}

// Gets photos as net.c does until there is nothing more to get. Returns how
// many it got, or -1 if it went wrong: a photo twice, or a bad slot.
static int fill(int *held, int slots, int n, int want)
{
    int got = 0;
    for (;;) {
        const int index = pcache_next(held, slots, n, want);
        if (index < 0) {
            return got;
        }
        const int slot = pcache_slot(held, slots, n, want);
        if (index >= n || holds(held, slots, index) || slot < 0 || slot >= slots || got > n) {
            return -1;
        }
        held[slot] = index;
        got++;
    }
}

static void test_rank(void)
{
    // 7 photos, the third on the screen: itself, the next, the one before...
    static const int line[7] = {2, 3, 1, 4, 0, 5, 6};
    for (int rank = 0; rank < 7; rank++) {
        CHECK(pcache_rank(7, 2, line[rank]) == rank);
    }
    // Round the end of the list.
    CHECK(pcache_rank(7, 6, 0) == 1);
    CHECK(pcache_rank(7, 0, 6) == 2);
    // An even number: the photo right across counts as ahead, once.
    CHECK(pcache_rank(4, 0, 2) == 3);
    CHECK(pcache_rank(1, 0, 0) == 0);
    // What does not exist.
    CHECK(pcache_rank(0, 0, 0) == -1);
    CHECK(pcache_rank(7, 7, 0) == -1);
    CHECK(pcache_rank(7, -1, 0) == -1);
    CHECK(pcache_rank(7, 0, 7) == -1);
    CHECK(pcache_rank(7, 0, -1) == -1);
    // Every photo has its own place, for any size and any photo on the screen.
    for (int n = 1; n <= 12; n++) {
        for (int want = 0; want < n; want++) {
            bool seen[12] = {false};
            for (int i = 0; i < n; i++) {
                const int rank = pcache_rank(n, want, i);
                CHECK(rank >= 0 && rank < n && !seen[rank]);
                if (rank >= 0 && rank < n) {
                    seen[rank] = true;
                }
            }
        }
    }
}

static void test_order(void)
{
    // An empty memory of 3 and 7 photos: the one wanted first, then the next,
    // then the one before, and then nothing.
    int held[3] = {-1, -1, -1};
    CHECK(pcache_next(held, 3, 7, 2) == 2);
    held[pcache_slot(held, 3, 7, 2)] = 2;
    CHECK(pcache_next(held, 3, 7, 2) == 3);
    held[pcache_slot(held, 3, 7, 2)] = 3;
    CHECK(pcache_next(held, 3, 7, 2) == 1);
    held[pcache_slot(held, 3, 7, 2)] = 1;
    CHECK(pcache_next(held, 3, 7, 2) == -1);
    // One step ahead: the new next comes, in the place of the one now two back.
    CHECK(pcache_next(held, 3, 7, 3) == 4);
    const int slot = pcache_slot(held, 3, 7, 3);
    CHECK(slot >= 0 && slot < 3 && held[slot] == 1);
    held[slot] = 4;
    CHECK(pcache_next(held, 3, 7, 3) == -1);
    CHECK(holds(held, 3, 2) && holds(held, 3, 3) && holds(held, 3, 4));
    // A jump far away: the photo wanted comes before its neighbors.
    CHECK(pcache_next(held, 3, 7, 6) == 6);
}

static void test_edges(void)
{
    int held[4] = {-1, -1, -1, -1};
    // Nothing to get.
    CHECK(pcache_next(held, 4, 0, 0) == -1);
    CHECK(pcache_next(held, 4, 7, -1) == -1);
    CHECK(pcache_next(held, 4, 7, 7) == -1);
    CHECK(pcache_next(held, 0, 7, 0) == -1);
    CHECK(pcache_slot(held, 0, 7, 0) == -1);
    // Fewer photos than slots: each one once, and the other slots stay empty.
    CHECK(fill(held, 4, 2, 1) == 2);
    CHECK(holds(held, 4, 0) && holds(held, 4, 1));
    // One photo, one slot.
    int one[1] = {-1};
    CHECK(fill(one, 1, 1, 0) == 1 && one[0] == 0);
    CHECK(fill(one, 1, 5, 3) == 1 && one[0] == 3);
    // A slot with a photo that the list does not have any more is used first.
    int stale[3] = {0, 9, 1};
    CHECK(pcache_slot(stale, 3, 5, 0) == 1);
}

// A walk through every size: after each step, the photo on the screen and
// its nearest neighbors are in memory, each once, and a step to the next
// photo costs one photo at most.
static void test_walk(void)
{
    for (int slots = 1; slots <= SLOTS_MAX; slots++) {
        for (int n = 1; n <= 20; n++) {
            int held[SLOTS_MAX];
            for (int i = 0; i < slots; i++) {
                held[i] = -1;
            }
            const int keep = slots < n ? slots : n;
            CHECK(fill(held, slots, n, 0) == keep);
            for (int step = 1; step <= 3 * n; step++) {
                const int want = step % n;
                const int got = fill(held, slots, n, want);
                CHECK(got >= 0 && got <= 1);
                for (int i = 0; i < n; i++) {
                    CHECK(holds(held, slots, i) == (pcache_rank(n, want, i) < keep));
                }
            }
            // And back, and a jump.
            for (int step = 0; step < n; step++) {
                const int want = (n - 1 - step) % n;
                CHECK(fill(held, slots, n, want) >= 0);
                CHECK(holds(held, slots, want));
            }
            CHECK(fill(held, slots, n, n / 2) >= 0 && holds(held, slots, n / 2));
        }
    }
}

int main(void)
{
    printf("pcache host tests\n");
    test_rank();
    test_order();
    test_edges();
    test_walk();
    if (failures) {
        printf("%d checks failed\n", failures);
        return 1;
    }
    printf("all checks passed\n");
    return 0;
}
