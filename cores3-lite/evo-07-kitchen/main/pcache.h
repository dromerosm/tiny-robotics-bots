// pcache: which photos to keep in memory around the one on the screen, so
// that the next and the one before are there before a finger asks for them.
// It holds no photo itself: the caller says which photo is in each slot.
//
// The photos are in a circle of n. Around photo `want`, the line of the
// nearest goes: itself, the next, the one before, two ahead, two back...
#pragma once

// The place of photo `index` in that line: 0 for `want` itself, 1 for the
// next, 2 for the one before, and so on. -1 for a photo that does not exist.
int pcache_rank(int n, int want, int index);

// The photo to get now: the first of the line that no slot holds, looking
// only at as many photos as there are slots. -1: they are all here, or there
// is nothing to get. held[i] is the photo in slot i, or -1 for an empty slot.
int pcache_next(const int *held, int slots, int n, int want);

// The slot for a photo that just came: an empty one, else the one with the
// photo farthest down the line. -1 with no slots.
int pcache_slot(const int *held, int slots, int n, int want);
