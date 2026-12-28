// SPDX-License-Identifier: GPL-2.0-only
// The names of Persona 4's songs (p3d_song_names.c), set from a sheet of titles made here: nothing but ink.
#include "p3d_bc7.c"
#include "p3d_song_names.c"

#include <stdio.h>

static int failures;
#define CHECK(ok, ...) do { if (!(ok)) failures++, fprintf(stderr, "line %d: ", __LINE__), fprintf(stderr, __VA_ARGS__), fputc('\n', stderr); } while (0)

enum { FIRST = 0x1000, EACH = HEAD + SIDE * SIDE, SIZE = FIRST + SHEETS * EACH };

static void put32(uint8_t *to, uint32_t v) {
    for (int i = 0; i < 4; i++) to[i] = (uint8_t)(v >> 8 * i);
}

static uint8_t opacity(const uint8_t *sheet, int part, int x, int y) {
    uint8_t points[16][4];
    const uint32_t px = (uint32_t)(EDGE + x), py = (uint32_t)(EDGE + STEP * ((part - 1) % PER_SHEET) + y);
    p3d_bc7_block(sheet + FIRST + EACH * ((part - 1) / PER_SHEET) + HEAD + block_at(px / 4, py / 4), points);
    CHECK(points[0][0] >= 254 && points[0][2] >= 254, "part %d is not white", part);
    return points[py % 4 * 4 + px % 4][3];
}

static void make(uint8_t *sheet) {
    memset(sheet, 0, SIZE);
    memcpy(sheet, "SPR6", 4);
    sheet[0x0e] = SHEETS, sheet[0x10] = 64;
    static uint8_t ink[4 * SIDE], block[16];
    memset(ink, 255, sizeof ink);
    put_block(block, ink);
    for (int i = 0; i < SHEETS; i++) {
        uint8_t *gnf = sheet + FIRST + EACH * i;
        put32(sheet + 0x20 + 44 * i + 40, (uint32_t)(FIRST + EACH * i));
        memcpy(gnf, "GNF ", 4);
        put32(gnf + 4, HEAD - 8), put32(gnf + 0x14, 41u << 20), put32(gnf + 0x18, (SIDE - 1) << 14 | (SIDE - 1)), put32(gnf + 0x1c, 13u << 20);
        for (int b = 0; b < SIDE * SIDE; b += 16) memcpy(gnf + HEAD + b, block, 16);
    }
}

int main(void) {
    // A block keeps the opacity of its points to the nearest of 16 steps, whichever end the first is at.
    static uint8_t points[4 * SIDE];
    for (int turn = 0; turn < 2; turn++) {
        uint8_t block[16], out[16][4];
        for (int i = 0; i < 16; i++) points[i / 4 * SIDE + i % 4] = (uint8_t)(turn ? 255 - 17 * i : 17 * i);
        put_block(block, points);
        p3d_bc7_block(block, out);
        for (int i = 0; i < 16; i++) CHECK(abs(out[i][3] - points[i / 4 * SIDE + i % 4]) <= 9, "point %d: %d", i, out[i][3]);
    }
    // Every letter of every name can be cut out of either sheet, and every name fits.
    static const struct { const SongLetter *letters; size_t count; } kSets[2] = {
        {kLetters3, sizeof kLetters3 / sizeof *kLetters3}, {kLetters5, sizeof kLetters5 / sizeof *kLetters5}};
    for (int set = 0; set < 2; set++)
        for (int song = 1; song <= SONGS; song++)
            for (const char *c = kNames[song] ? kNames[song] : ""; *c; c++) {
                size_t i = 0;
                while (i < kSets[set].count && kSets[set].letters[i].letter != *c) i++;
                CHECK(*c == ' ' || *c == '|' || i < kSets[set].count, "Persona %d's has no %c", set ? 5 : 3, *c);
            }
    uint8_t *sheet = malloc(SIZE), *before = malloc(SIZE);
    for (int look = 3; look <= 5; look += 2) {
        make(sheet);
        CHECK(p3d_song_names(sheet, SIZE, look), "Persona %d's sheet is refused", look);
        for (int song = 1; song <= SONGS; song++) {
            int first = WIDE, last = -1, top = HIGH, bottom = -1;
            for (int y = 0; y < HIGH; y++)
                for (int x = 0; x < WIDE; x++)
                    if (opacity(sheet, song, x, y) > 128) {
                        if (x < first) first = x;
                        if (x > last) last = x;
                        if (y < top) top = y;
                        if (y > bottom) bottom = y;
                    }
            if (!kNames[song]) { CHECK(last < 0, "song %d has a name", song); continue; }
            const int two = strchr(kNames[song], '|') != NULL;
            CHECK(first <= 8 && last > 100 && last < WIDE - 100, "song %d is from %d to %d", song, first, last);
            CHECK(two ? top < 10 && bottom > 85 : top > 25 && bottom < 86, "song %d is from row %d to %d", song, top, bottom);
        }
    }
    // Of a letter's box only its own shape is kept, with the soft edge.
    uint8_t box[5 * 12] = {0};
    for (int y = 0; y < 5; y++) box[12 * y + 2] = box[12 * y + 3] = 255, box[12 * y + 4] = 60;
    box[12 * 1 + 9] = box[12 * 2 + 9] = 200, box[12 * 1 + 8] = 60;
    keep_letter(box, 12, 5);
    CHECK(box[12 + 3] == 255 && box[12 + 4] == 60 && !box[12 + 9] && !box[24 + 9] && !box[12 + 8], "a neighbour's part stays in a letter's box");
    // Other formats stay as they are.
    make(sheet);
    sheet[FIRST + EACH + 0x16] = 0;
    memcpy(before, sheet, SIZE);
    CHECK(!p3d_song_names(sheet, SIZE, 3) && !memcmp(sheet, before, SIZE), "another picture format is taken");
    make(sheet);
    CHECK(!p3d_song_names(sheet, SIZE - 1, 3), "a cut off sheet is taken");
    free(sheet), free(before);
    if (failures) return 1;
    puts("song names: ok");
    return 0;
}
