// SPDX-License-Identifier: GPL-2.0-only
// The faces of Persona 4's dancers (p3d_face_badge.c) and the picture format they are read from (p3d_bc7.c), with pictures
// made here.
#include "p3d_bc7.c"
#include "p3d_face_badge.c"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(ok, ...) do { if (!(ok)) failures++, fprintf(stderr, "line %d: ", __LINE__), fprintf(stderr, __VA_ARGS__), fputc('\n', stderr); } while (0)

static void put(uint8_t *block, unsigned *at, unsigned count, unsigned value) {
    for (unsigned i = 0; i < count; i++, ++*at) block[*at >> 3] = (uint8_t)(block[*at >> 3] | (value >> i & 1) << (*at & 7));
}

// Mode 6: one pair of colors of 7 bits and one more, 16 steps between them.
static void mode6(uint8_t *block, const unsigned from[4], const unsigned to[4], const uint8_t steps[16]) {
    unsigned at = 0;
    memset(block, 0, 16);
    put(block, &at, 7, 1u << 6);
    for (int c = 0; c < 4; c++) put(block, &at, 7, from[c] >> 1), put(block, &at, 7, to[c] >> 1);
    put(block, &at, 1, from[0] & 1), put(block, &at, 1, to[0] & 1);
    for (int i = 0; i < 16; i++) put(block, &at, i ? 4 : 3, steps[i]);
}

int main(void) {
    uint8_t block[16], out[16][4];
    const unsigned black[4] = {1, 1, 1, 255}, white[4] = {255, 255, 255, 255}, clear[4] = {0, 0, 0, 0};
    uint8_t steps[16];
    for (int i = 0; i < 16; i++) steps[i] = (uint8_t)i;
    mode6(block, black, white, steps);
    p3d_bc7_block(block, out);
    static const int kWeights[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};
    for (int i = 0; i < 16; i++) {
        const int want = ((64 - kWeights[i]) * 1 + kWeights[i] * 255 + 32) / 64;
        CHECK(out[i][0] == want && out[i][2] == want && out[i][3] == 255, "point %d: %d, not %d", i, out[i][0], want);
    }
    // Mode 5, with the red and the opacity exchanged.
    unsigned at = 0;
    memset(block, 0, sizeof block);
    put(block, &at, 6, 1u << 5), put(block, &at, 2, 1);
    for (int c = 0; c < 3; c++) put(block, &at, 7, 127), put(block, &at, 7, 127);
    put(block, &at, 8, 40), put(block, &at, 8, 40);
    p3d_bc7_block(block, out);
    CHECK(out[7][0] == 40 && out[7][1] == 255 && out[7][3] == 255, "mode 5: %d %d %d", out[7][0], out[7][1], out[7][3]);
    // Mode 1, whose second subset is the lower half in partition 13.
    at = 0;
    memset(block, 0, sizeof block);
    put(block, &at, 2, 2), put(block, &at, 6, 13);
    for (int c = 0; c < 3; c++) put(block, &at, 12, 0), put(block, &at, 12, 0xfff);
    put(block, &at, 2, 2);
    p3d_bc7_block(block, out);
    CHECK(out[0][0] == 0 && out[7][1] == 0 && out[8][0] == 255 && out[15][2] == 255, "mode 1: %d %d", out[0][0], out[15][2]);
    memset(block, 0, sizeof block);
    p3d_bc7_block(block, out);
    CHECK(out[0][0] == 0 && out[0][3] == 0, "a block of no mode is not clear");

    // A picture of 1024 x 1024: black on the left half of dancer 1's face, white on the right, clear above it.
    enum { SIDE = 1024, HEAD = 0x100 };
    uint8_t *file = calloc(1, HEAD + SIDE * SIDE), *sheet = malloc(P3D_FACE_SHEET);
    memcpy(file, "GNF ", 4), put32(file + 4, 0xf8);
    put32(file + 0x14, 41u << 20), put32(file + 0x18, (SIDE - 1) | (uint32_t)(SIDE - 1) << 14), put32(file + 0x1c, 13u << 20);
    memset(steps, 0, sizeof steps);
    for (unsigned y = 0; y < SIDE / 4; y++)
        for (unsigned x = 0; x < SIDE / 4; x++) {
            unsigned in_tile = 0;
            for (unsigned i = 0; i < 3; i++) in_tile |= (x >> i & 1) << 2 * i | (y >> i & 1) << (2 * i + 1);
            const unsigned *color = y < 60 ? clear : x < 118 ? black : white; // the face's middle is at (471, 297)
            mode6(file + HEAD + 16 * ((size_t)(y / 8 * (SIDE / 32) + x / 8) * 64 + in_tile), color, color, steps);
        }
    CHECK(p3d_face_sheet(sheet) == P3D_FACE_SHEET && !memcmp(sheet, "SPR6", 4), "no sheet");
    CHECK(p3d_face_draw(sheet, 1, file, HEAD + SIDE * SIDE), "the picture was not taken");
    const uint8_t *image = sheet + P3D_FACE_SHEET - 1024 * 512;
#define POINT(x, y) image[(511 - 1 - (y)) * 1024 + 1 + (x)]
    enum { HALF = P3D_FACE_SIDE / 2 };
    CHECK(POINT(HALF - 30, HALF) == 0x3f, "ink: %02x", POINT(HALF - 30, HALF));
    CHECK(POINT(HALF + 30, HALF) == 0xff, "white: %02x", POINT(HALF + 30, HALF));
    CHECK((POINT(HALF, 12) & 15) == 0, "above the head: %02x", POINT(HALF, 12));
    CHECK(POINT(HALF, 3) == 0xff && POINT(3, HALF) == 0xff, "the ring: %02x %02x", POINT(HALF, 3), POINT(3, HALF));
    CHECK((POINT(3, 3) & 15) == 0, "outside of the ring: %02x", POINT(3, 3));
    // What it cannot read it leaves.
    CHECK(!p3d_face_draw(sheet, 1, file, SIDE * SIDE), "a cut file was taken");
    put32(file + 0x14, 10u << 20);
    CHECK(!p3d_face_draw(sheet, 1, file, HEAD + SIDE * SIDE), "another format was taken");
    CHECK(!p3d_face_draw(sheet, 1, file, 10), "ten bytes were taken");
    free(file), free(sheet);
    if (!failures) puts("ok");
    return failures != 0;
}
