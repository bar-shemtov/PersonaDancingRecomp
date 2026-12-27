// SPDX-License-Identifier: GPL-2.0-only
// A round or square picture from a drawing that is small and not in the middle (games/p3d/p3d_movie_badge.c).
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include "p3d_movie_badge.c"

enum { SIZE = TGA_HEAD + PALETTE + SIDE * SIDE + 26 };
static uint8_t file[SIZE], before[SIZE];

static void drawing(int upward) { // blue, 101 x 101 points from (300, 40)
    memset(file, 0, sizeof file);
    file[1] = file[2] = file[6] = 1, file[7] = 32, file[13] = file[15] = SIDE >> 8, file[16] = 8, file[17] = upward ? 8 : 0x28;
    memcpy(file + TGA_HEAD + 4, "\xff\0\0\xff", 4);
    for (int y = 40; y <= 140; y++)
        memset(file + TGA_HEAD + PALETTE + (size_t)(upward ? SIDE - 1 - y : y) * SIDE + 300, 1, 101);
}

static int color(int x, int y) { // the first color of the block with the point, 565
    const uint8_t *b = file + DDS_HEAD + (size_t)(y / 4) * (SIDE / 4) * BLOCK + (size_t)(x / 4) * BLOCK;
    return b[0] ? b[8] | b[9] << 8 : -1; // -1: clear
}

int main(void) {
    static uint8_t first[SIZE];
    for (int upward = 0; upward < 2; upward++) {
        drawing(upward);
        assert(p3d_movie_badge(file, sizeof file, 0));
        assert(!memcmp(file, "DDS ", 4) && !memcmp(file + 84, "DXT5", 4) && file[13] == 2 && file[17] == 2);
        assert(color(256, 256) == 0x1f && color(120, 120) == 0x1f && color(392, 392) == 0x1f); // the drawing, larger, in the middle
        assert(color(256, 60) >> 11 >= 30 && (color(256, 60) & 31) < 16);                      // yellow above it
        assert(color(256, 36) == 0xffff && color(256, 16) >> 11 == 6);                         // the white ring, the dark one
        assert(color(0, 0) == -1 && color(508, 508) == -1);
        if (upward) assert(!memcmp(first, file, DDS_HEAD + SIDE * SIDE));
        memcpy(first, file, sizeof file);
    }
    // For Persona 5's menus: a square to the edges, white, dark and yellow from the outside, nothing clear.
    drawing(0);
    assert(p3d_movie_badge(file, sizeof file, 1));
    assert(color(256, 256) == 0x1f && color(76, 76) == 0x1f && color(436, 436) == 0x1f);
    assert(color(0, 0) == 0xffff && color(508, 508) == 0xffff && color(256, 8) == 0xffff);
    assert(color(256, 32) >> 11 == 6 && color(32, 32) >> 11 == 6);
    assert(color(56, 56) >> 11 >= 30 && (color(56, 56) & 31) < 16);
    // Other files stay as they are.
    for (int i = 0; i < 4; i++) {
        drawing(0);
        size_t size = sizeof file;
        if (i == 0) file[16] = 32;
        if (i == 1) size = TGA_HEAD + PALETTE + SIDE * SIDE - 1;
        if (i == 2) memcpy(file, "GNF ", 4);
        if (i == 3) memset(file + TGA_HEAD + PALETTE, 0, SIDE * SIDE); // nothing drawn
        memcpy(before, file, sizeof file);
        assert(!p3d_movie_badge(file, size, i & 1) && !memcmp(before, file, sizeof file));
    }
    // A background: its middle comes to the corner; one in another format stays as it is.
    enum { GROUND_SIZE = GNF_HEAD + GROUND_BLOCKS * GROUND_BLOCKS * BLOCK };
    static uint8_t gnf[GROUND_SIZE];
    static const uint32_t kTexture[] = {0, 41 << 20, 2047 | 2047 << 14, 13 << 20};
    memcpy(gnf, "GNF \xf8", 5), memcpy(gnf + 0x10, kTexture, sizeof kTexture);
    // Block (16, 121) is point (64, 484): tile 15 * 64 + 2, and (0, 1) in it. Block (17, 122) is (1, 2) there.
    memset(gnf + GNF_HEAD + ((15 * 64 + 2) * 64 + 2) * BLOCK, 7, BLOCK);
    memset(gnf + GNF_HEAD + ((15 * 64 + 2) * 64 + 9) * BLOCK, 8, BLOCK);
    gnf[0x16] ^= 0x10;
    assert(!p3d_movie_ground(gnf, sizeof gnf) && !gnf[GNF_HEAD]);
    gnf[0x16] ^= 0x10;
    assert(!p3d_movie_ground(gnf, sizeof gnf - 1) && !gnf[GNF_HEAD]);
    assert(p3d_movie_ground(gnf, sizeof gnf) && gnf[GNF_HEAD] == 7 && gnf[GNF_HEAD + 3 * BLOCK] == 8 && !gnf[GNF_HEAD + BLOCK]);
    puts("pass");
}
