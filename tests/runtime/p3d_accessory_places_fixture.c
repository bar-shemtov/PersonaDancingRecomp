// SPDX-License-Identifier: GPL-2.0-only
// Where Persona 4's dancers wear their accessories (p3d_accessory_places.c), with a file made here.
#include "p3d_accessory_places.c"

#include <stdlib.h>

static int failures;
#define CHECK(ok, ...) do { if (!(ok)) failures++, fprintf(stderr, "line %d: ", __LINE__), fprintf(stderr, __VA_ARGS__), fputc('\n', stderr); } while (0)

enum { DANCER = 5, SIZE = 0x18 + 0x10 + 4 * 0x50 };

// Two costumes, the first without accessories. The second has a common pair of glasses, a weapon, the dancer's own pair
// and one of another dancer.
static void make(uint8_t *file) {
    static const char *const names[] = {"acc000_05", "acc005_90", "acc005_01", "acc004_02"};
    memset(file, 0, SIZE);
    put32(file, 0x4b505145), put32(file + 8, 2), put32(file + 0x14, 4); // from the place it is written at
    uint8_t *list = file + 0x18;
    put32(list, 0x50495145), put32(list + 8, 4), put32(list + 12, 0x50);
    for (int i = 0; i < 4; i++) {
        uint8_t *entry = list + 0x10 + 0x50 * i;
        strcpy((char *)entry, names[i]);
        strcpy((char *)entry + 0x14, "head"), put32(entry + 0x28, 7), put32(entry + 0x2c, 100u + (unsigned)i);
    }
}

int main(void) {
    uint8_t file[SIZE], out[512];
    uint64_t own[2];
    make(file);
    const size_t size = p3d_accessory_places(file, sizeof file, DANCER, NULL, own);
    CHECK(size == 0x10 + 8 + 2 * 0x50, "size %zu", size);
    CHECK(own[0] == 1u << 1 && !own[1], "own %llx", (unsigned long long)own[0]);
    memset(out, 0xee, sizeof out);
    CHECK(p3d_accessory_places(file, sizeof file, DANCER, out, own) == size, "another size with room");
    CHECK(out[size] == 0xee, "written past the end");
    CHECK(!memcmp(out, "AFB", 4) && get32(out + 4) == 1 && get32(out + 8) == size && get32(out + 12) == 1, "head");
    CHECK(get32(out + 0x10) == (1 | 2 << 16) && get32(out + 0x14) == 8, "costume 1 has %x at %x", get32(out + 0x10), get32(out + 0x14));
    const uint8_t *first = out + 0x18, *second = first + 0x50;
    CHECK(!strcmp((const char *)first, "acc005_01") && get32(first + 0x2c) == 102, "the dancer's own first: %s", (const char *)first);
    CHECK(!strcmp((const char *)second, "acc005_05") && get32(second + 0x2c) == 100, "the common one by the dancer's name: %s", (const char *)second);
    CHECK(!strcmp((const char *)second + 0x14, "head") && get32(second + 0x28) == 7, "bone and flags");
    CHECK(get32(first + 0x10) != get32(second + 0x10), "one hash for two names");
    uint32_t hash = 0;
    for (const char *c = "acc005_05"; *c; c++) hash = hash * 0x89 + (uint8_t)*c;
    CHECK(get32(second + 0x10) == hash, "hash of the new name");

    // Damaged files, each in a block of its size: no byte past it may be read.
    for (size_t cut = 0; cut < SIZE; cut++) {
        uint8_t *part = malloc(cut ? cut : 1);
        memcpy(part, file, cut);
        CHECK(!p3d_accessory_places(part, cut, DANCER, NULL, own), "%zu bytes were enough", cut);
        free(part);
    }
    static const struct { size_t at; uint32_t value; } kDamage[] = {{0, 0}, {8, 65}, {8, ~0u}, {0x14, ~0u}, {0x18, 0}, {0x20, ~0u}, {0x24, 0x4c}};
    for (size_t i = 0; i < sizeof kDamage / sizeof kDamage[0]; i++) {
        make(file);
        put32(file + kDamage[i].at, kDamage[i].value);
        CHECK(!p3d_accessory_places(file, sizeof file, DANCER, NULL, own), "damage %zu was not seen", i);
    }

    // Bit 19 + kind of a costume's dancers: not with this kind.
    CHECK(p3d_accessory_fits(1, 1u << 20, 0, 0), "nothing fits all");
    CHECK(!p3d_accessory_fits(1, 1u << 20, 1, P3D_GLASSES) && p3d_accessory_fits(1, 1u << 20, 1, P3D_MASK), "no glasses");
    CHECK(!p3d_accessory_fits(1, 1u << 24, 1, P3D_WIG) && !p3d_accessory_fits(1, 0, 1, 7), "no wig, no such kind");
    CHECK(!p3d_accessory_fits(93, 0, 63, P3D_GLASSES) && !p3d_accessory_fits(202, 0, 250, P3D_GLASSES), "the two by name");
    CHECK(!p3d_accessory_fits(158, 0, 1, P3D_OWL_MASK) && p3d_accessory_fits(166, 0, 1, P3D_OWL_MASK), "the eight costumes");
    const uint32_t rise = 1 << 5, miku = 1 << 14;
    for (unsigned a = P3D_GLASSES; a <= P3D_OWL_MASK; a++) {
        CHECK(p3d_accessories_fit(a, rise, 0, 0) && p3d_accessories_fit(0, 0, a, rise) && !p3d_accessories_fit(a, rise, a, rise), "kind %u", a);
        for (unsigned b = P3D_GLASSES; b <= P3D_OWL_MASK; b++)
            CHECK(p3d_accessories_fit(a, miku, b, miku) == p3d_accessories_fit(b, miku, a, miku), "%u and %u depend on the order", a, b);
    }
    CHECK(p3d_accessories_fit(P3D_GLASSES, rise, P3D_HEADPHONES, rise) && !p3d_accessories_fit(P3D_GLASSES, rise, P3D_MASK, rise), "glasses");
    CHECK(p3d_accessories_fit(P3D_OWL_MASK, rise, P3D_HEADPHONES, rise) && !p3d_accessories_fit(P3D_OWL_MASK, rise, P3D_CONTACTS, rise), "owl mask");
    CHECK(!p3d_accessories_fit(P3D_MASK, rise, P3D_WIG, rise) && p3d_accessories_fit(P3D_MASK, miku, P3D_WIG, miku), "mask and wig");
    if (failures) return 1;
    puts("Persona 4 accessory places: passed");
    return 0;
}
