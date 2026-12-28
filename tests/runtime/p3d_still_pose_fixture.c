// SPDX-License-Identifier: GPL-2.0-only
// Every key of a motion gets the value of one moment (games/p3d/p3d_still_pose.c).
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "p3d_still_pose.c"

enum { KEYS = 4, TRACKS = 2, AFTER = 24 };
static uint8_t file[4096], before[4096];
static size_t size, keys_at[TRACKS];
static const size_t kEach[TRACKS] = {40, 14}; // of the kinds 2 and 28

static void put(uint32_t value, int bytes) { while (bytes--) file[size++] = (uint8_t)(value >> 8 * bytes); }
static void put_seconds(float value) { uint32_t bits; memcpy(&bits, &value, 4); put(bits, 4); }

static void motion(uint32_t second_kind) { // one part with two tracks, a key each half second; key i is filled with i + 1
    memset(file, 0, sizeof file);
    memcpy(file, "GFS0", 4), size = HEAD;
    put(0x01105070, 4), put(MOTIONS, 4), put(0, 4), put(0, 4), put(0, 4), put(1, 4);
    put(0, 4), put_seconds(1.5f), put(1, 4);
    put(1, 2), put(7, 4), put(4, 2), put(0x626f6e65, 4), put(0, 4), put(TRACKS, 4);
    for (int t = 0; t < TRACKS; t++) {
        put(t ? second_kind : 2, 4), put(KEYS, 4);
        for (int i = 0; i < KEYS; i++) put_seconds(0.5f * (float)i);
        keys_at[t] = size;
        for (int i = 0; i < KEYS; i++) memset(file + size, i + 1, kEach[t]), size += kEach[t];
        if (t) memset(file + size, 0x55, AFTER), size += AFTER;
    }
    memset(file + size, 0x66, 28), size += 28; // what follows the motions
}

static int run(size_t length, float seconds) { // in memory of exactly that length, for the address sanitizer
    uint8_t *copy = malloc(length);
    memcpy(copy, file, length);
    const int done = p3d_still_pose(copy, length, seconds);
    memcpy(file, copy, length);
    free(copy);
    return done;
}

int main(void) {
    static const struct { float seconds; uint8_t key; } kMoments[] = {{0, 1}, {0.49f, 1}, {0.5f, 2}, {1.2f, 3}, {1.5f, 4}, {99, 4}};
    for (size_t m = 0; m < sizeof kMoments / sizeof kMoments[0]; m++) {
        motion(28);
        memcpy(before, file, sizeof file);
        for (int t = 0; t < TRACKS; t++) memset(before + keys_at[t], kMoments[m].key, KEYS * kEach[t]);
        assert(run(size, kMoments[m].seconds) && !memcmp(before, file, sizeof file)); // the keys and nothing else
    }
    // Anything else, or a file that ends too early, stays as it is.
    motion(99); // the first track is fine
    memcpy(before, file, sizeof file);
    assert(!run(size, 1) && !memcmp(before, file, sizeof file));
    motion(28);
    file[0] = 'X';
    assert(!run(size, 1));
    motion(28);
    memcpy(before, file, sizeof file);
    for (size_t length = 1; length < size - 28; length++) assert(!run(length, 1) && !memcmp(before, file, sizeof file));
    puts("pass");
}
