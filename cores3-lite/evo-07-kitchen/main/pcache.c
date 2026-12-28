// pcache: see pcache.h.
#include "pcache.h"

int pcache_rank(int n, int want, int index)
{
    if (n <= 0 || want < 0 || want >= n || index < 0 || index >= n) {
        return -1;
    }
    const int ahead = (index - want + n) % n;
    const int back = n - ahead;
    if (ahead == 0) {
        return 0;
    }
    return ahead <= back ? 2 * ahead - 1 : 2 * back;
}

// The photo at place `rank` of the line: the other way round.
static int at_rank(int n, int want, int rank)
{
    const int step = rank % 2 ? (rank + 1) / 2 : -(rank / 2);
    return ((want + step) % n + n) % n;
}

static int find(const int *held, int slots, int index)
{
    for (int i = 0; i < slots; i++) {
        if (held[i] == index) {
            return i;
        }
    }
    return -1;
}

int pcache_next(const int *held, int slots, int n, int want)
{
    if (n <= 0 || want < 0 || want >= n) {
        return -1;
    }
    const int look = slots < n ? slots : n;
    for (int rank = 0; rank < look; rank++) {
        const int index = at_rank(n, want, rank);
        if (find(held, slots, index) < 0) {
            return index;
        }
    }
    return -1;
}

int pcache_slot(const int *held, int slots, int n, int want)
{
    int slot = -1, farthest = -1;
    for (int i = 0; i < slots; i++) {
        const int rank = pcache_rank(n, want, held[i]);
        if (rank < 0) {
            return i; // empty, or a photo that is not in the list any more
        }
        if (rank > farthest) {
            farthest = rank;
            slot = i;
        }
    }
    return slot;
}
