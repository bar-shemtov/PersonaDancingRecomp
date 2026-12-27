// SPDX-License-Identifier: GPL-2.0-only
// The Persona 3 cast's portraits: the pictures' form, their textures, and which one the menu draws.
#include <assert.h>
#define recomp_call_guest runtime_call_guest // the header's own needs the translated game
#include "recomp_runtime.h"
#undef recomp_call_guest
#define recomp_call_guest fixture_call_guest
static void fixture_call_guest(GuestContext *ctx, uint64_t address);
#include "p3d_portraits.c"
#include "ps4_game.c"

#define NAMES 0x10000ull
#define PORTRAIT 0x3000ull
#define TEXTURE 0x100000ull
static int files, requested, found, loaded = 1;

int p3d_other_game_ready(void) { return files; }
uint64_t recomp_vm_alloc_named(GuestContext *ctx, size_t size, int prot, int flags, const char *name) { return NAMES; }

static void fixture_call_guest(GuestContext *ctx, uint64_t address) {
    const Game *g = game();
    const char *name = (const char *)(ctx->mem_base + (address == g->resource_member ? ctx->rdx : ctx->rsi));
    char expected[NAME_SIZE];
    assert(!(ctx->rsp & 15) && ctx->rdi == 0x900);
    if (address == g->resource_member) {
        snprintf(expected, sizeof expected, "PORTRAIT_%u", p3d_portraits[requested++].dancer);
        assert(!strcmp(name, expected) && ctx->rsi == GROUP_PORTRAITS && ctx->rcx == g->archive && ctx->r8 == FIRST_PORTRAIT && !ctx->r9);
    } else {
        assert(address == g->resource_find && !strncmp(name, "PORTRAIT_", 9));
        found = atoi(name + 9);
        ctx->rax = loaded ? PORTRAIT : 0;
    }
    ctx->rdi = ctx->rsi = ctx->rcx = ctx->rdx = 0xdead;
}

static uint32_t bits(const uint8_t *block, int at, int count) {
    uint32_t value = 0;
    for (int i = 0; i < count; i++) value |= (uint32_t)(block[(at + i) >> 3] >> ((at + i) & 7) & 1) << i;
    return value;
}

// Reads one point of the texture as the format describes it (BC7 mode 5, thin 1D tiles).
static void texture_point(const uint8_t *texture, int x, int y, int *grey, int *alpha) {
    static const int weight[] = {0, 21, 43, 64};
    int at = (y / 32 * 16 + x / 32) * 64;
    for (int b = 0; b < 3; b++) at += ((x / 4) >> b & 1) << (2 * b) | ((y / 4) >> b & 1) << (2 * b + 1);
    const uint8_t *block = texture + at * 16;
    assert(bits(block, 0, 6) == 32 && !bits(block, 6, 2));
    const int i = y % 4 * 4 + x % 4;
    int ends[2];
    for (int e = 0; e < 2; e++) {
        const uint32_t v = bits(block, 8 + 7 * e, 7);
        assert(v == bits(block, 22 + 7 * e, 7) && v == bits(block, 36 + 7 * e, 7));
        ends[e] = (int)(v << 1 | v >> 6);
    }
    int w = weight[i ? bits(block, 66 + 2 * i - 1, 2) : bits(block, 66, 1)];
    *grey = ((64 - w) * ends[0] + w * ends[1] + 32) >> 6;
    w = weight[i ? bits(block, 97 + 2 * i - 1, 2) : bits(block, 97, 1)];
    *alpha = ((64 - w) * (int)bits(block, 50, 8) + w * (int)bits(block, 58, 8) + 32) >> 6;
}

static char *read_all(const char *path, size_t *size) {
    FILE *f = fopen(path, "rb");
    assert(f && !fseek(f, 0, SEEK_END));
    *size = (size_t)ftell(f);
    char *data = calloc(1, *size + 1);
    rewind(f);
    assert(data && fread(data, 1, *size, f) == *size);
    fclose(f);
    return data;
}

static void check_picture(const char *coded, const char *plain) {
    size_t size, plain_size;
    char *picture = read_all(coded, &size), *points = read_all(plain, &plain_size);
    uint8_t *decoded = malloc(POINTS * POINTS), *texture = malloc(P3D_PORTRAIT_BYTES);
    assert(plain_size == POINTS * POINTS && read_points(picture, decoded) && !memcmp(decoded, points, plain_size));
    assert(p3d_portrait_texture(picture, texture));
    for (int y = 0; y < 512; y++) {
        for (int x = 0; x < 512; x++) {
            int drawn = 0, white = 0, grey, alpha;
            for (int i = 0; i < 4; i++) {
                const int p = points[(y * 2 + i / 2) * 1024 + x * 2 + i % 2];
                drawn += p != 0, white += p == 2;
            }
            texture_point(texture, x, y, &grey, &alpha);
            assert(abs(alpha - 255 * drawn / 4) <= 45 && (drawn % 4 || alpha == 255 * drawn / 4));
            assert(abs(grey - (drawn ? 255 * white / drawn : 0)) <= 45);
        }
    }
    // Damaged data: cut off, a character that does not belong, and more points than there are.
    picture[size / 2] = 0;
    assert(!p3d_portrait_texture(picture, texture));
    picture[size / 2] = '*';
    assert(!p3d_portrait_texture(picture, texture));
    assert(!p3d_portrait_texture("", texture) && !p3d_portrait_texture("////////", texture));
    free(picture), free(points), free(decoded), free(texture);
}

static void check_game(const char *title) {
    static GuestContext context;
    GuestContext *ctx = &context;
    memset(ctx, 0, sizeof *ctx);
    free(g_textures);
    g_names = 0, g_textures = NULL, files = requested = 0;
    ctx->mem_size = TEXTURE + P3D_PORTRAIT_BYTES;
    ctx->mem_base = calloc(1, ctx->mem_size);
    assert(ctx->mem_base);
    ps4_game_select(title);
    ctx->rsp = 0x8000, ctx->r13 = 0x2000;
    MEM_U64(0x2008) = 0x900;
    MEM_U64(PORTRAIT) = 0x3100, MEM_U64(0x3108) = 0x3200;
    MEM_U32(0x3200) = TEXTURE >> 8, MEM_U32(0x3204) = 41u << 20, MEM_U32(0x3208) = 511u | 511u << 14;

    // Without the other game's files there are no Persona 3 dancers here.
    p3d_hook_portraits(ctx);
    ctx->rdi = 0x900, ctx->rsi = 0x7777, MEM_U32(0x2004) = 101;
    p3d_hook_portrait(ctx);
    assert(!requested && ctx->rsi == 0x7777);

    files = 1;
    p3d_hook_portraits(ctx);
    assert(requested == (int)p3d_portrait_count && ctx->rsp == 0x8000);
    // Persona 5's cast keeps its own.
    ctx->rdi = 0x900, MEM_U32(0x2004) = 201, ctx->rsi = 0x7777;
    p3d_hook_portrait(ctx);
    assert(ctx->rsi == 0x7777 && !ctx->mem_base[TEXTURE]);
    static const uint32_t cast[] = {101, 102, 103, 104, 105, 106, 107, 108, 111};
    assert(p3d_portrait_count == sizeof cast / sizeof cast[0]);
    uint8_t *expected = malloc(P3D_PORTRAIT_BYTES);
    for (size_t i = 0; i < p3d_portrait_count; i++) {
        ctx->rdi = 0x900, ctx->rsi = 0x7777, MEM_U32(0x2004) = cast[i];
        p3d_hook_portrait(ctx);
        assert(p3d_portraits[i].dancer == cast[i] && found == (int)cast[i] && ctx->rdi == 0x900);
        assert(ctx->rsi == NAMES + i * NAME_SIZE && ctx->rsp == 0x8000);
        assert(p3d_portrait_texture(p3d_portraits[i].picture, expected));
        assert(!memcmp(ctx->mem_base + TEXTURE, expected, P3D_PORTRAIT_BYTES));
    }
    free(expected);
    loaded = 0, memset(ctx->mem_base + TEXTURE, 0, P3D_PORTRAIT_BYTES); // not loaded: the game's own check speaks
    p3d_hook_portrait(ctx);
    assert(!ctx->mem_base[TEXTURE]);
    loaded = 1;
    requested = 0, p3d_hook_portraits(ctx); // the menu opens again
    assert(requested == (int)p3d_portrait_count);
    // Places: who is not as tall as the one with the same number in Persona 5's cast.
    static const uint32_t places[][2] = {{101, 101}, {103, 101}, {203, 203}, {108, 110}, {208, 208}, {111, 101}, {210, 210}};
    for (size_t i = 0; i < sizeof places / sizeof places[0]; i++) {
        ctx->rbx = places[i][0], p3d_hook_menu_place(ctx);
        assert(ctx->rbx == places[i][1]);
    }
    free(ctx->mem_base);
}

int main(int count, char **argument) {
    assert(count == 3);
    check_picture(argument[1], argument[2]);
    check_game("CUSA12636");
    check_game("CUSA12380");
    puts("portraits: ok");
    return 0;
}
