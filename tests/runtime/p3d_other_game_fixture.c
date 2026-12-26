// SPDX-License-Identifier: GPL-2.0-only
// Synthetic song tables and paths for the hooks that add the other game's songs.
#include <assert.h>
#define recomp_call_guest runtime_call_guest // the header's own needs the translated game
#include "recomp_runtime.h"
#undef recomp_call_guest
#define recomp_call_guest fixture_call_guest
static void fixture_call_guest(GuestContext *ctx, uint64_t address);
#include "p3d_other_game.c"

static int forwarded, found = 1, requests;
Ps4Config *ps4_config_get(void) { return NULL; }
int ps4_config_other_game_folder(const Ps4Config *cfg, Ps4GetenvFn get, char *buf, size_t size) { return 0; }
int ps4_vfs_mount(const char *guest, const char *host) { return -1; }
bool ps4_sfo_load_file(Ps4SfoContext *ctx, const char *path) { return false; }
bool ps4_sfo_get_string(const Ps4SfoContext *ctx, const char *key, char *out, size_t size) { return false; }
void ps4_sfo_free(Ps4SfoContext *ctx) {}
uint64_t recomp_vm_alloc_named(GuestContext *ctx, size_t size, int prot, int flags, const char *name) { return 0x10000; }
void orig_p3d_mount_base_archives(GuestContext *ctx) { forwarded++; }
void orig_p3d_song_available(GuestContext *ctx) { forwarded++; }
void orig_p3d_song_addon(GuestContext *ctx) { forwarded++; }
void orig_p3d_song_title_part(GuestContext *ctx) { ctx->rax = 77, forwarded++; }
void orig_p3d_sprite_record(GuestContext *ctx) { forwarded++; }
static void fixture_call_guest(GuestContext *ctx, uint64_t address) {
    assert(!(ctx->rsp & 15));
    const char *memory = (const char *)ctx->mem_base;
    if (address == RESOURCE_FIND) {
        assert(!strcmp(memory + ctx->rdi, "MUSIC_TITLE_P5"));
        ctx->rax = found ? 0x30000 : 0;
    } else if (address == RESOURCE_FILE) {
        assert(!strcmp(memory + ctx->rcx, "mainmenu/G_init_P5.bin") && ctx->rdi == 0x5000);
        requests++;
    } else {
        assert(address == RESOURCE_MEMBER && !strcmp(memory + ctx->rcx, "COMMON_ARC_P5") && ctx->r8 == 1);
        requests++;
    }
}

static uint64_t call(GuestContext *ctx, void (*fn)(GuestContext *), uint32_t rdi, uint32_t rsi) {
    ctx->rsp = 0x20008;
    ctx->rdi = rdi, ctx->rsi = rsi, ctx->rax = 77;
    fn(ctx);
    return ctx->rax;
}

int main(void) {
    static GuestContext context;
    GuestContext *ctx = &context;
    ctx->mem_size = 0xa00000;
    ctx->mem_base = calloc(1, ctx->mem_size);
    assert(ctx->mem_base);
    const uint64_t table = 0x40000;
    for (int language = 0; language < SONG_LANGUAGES; language++) {
        MEM_U64(SONG_GROUPS + 64ULL * language + 32) = table;
        MEM_U32(SONG_GROUPS + 64ULL * language + 40) = 44;
    }
    for (int n = 0; n < 44; n++) MEM_U32(table + n * SONG_SIZE + SONG_FLAGS) = OTHER_FLAG;

    // Without the other game's folder every hook leaves the game alone.
    p3d_mount_base_archives(ctx);
    p3d_hook_init_resources(ctx);
    assert(forwarded == 1 && !requests && !g_songs_enabled);
    assert(call(ctx, p3d_song_available, 201, 0) == 77 && call(ctx, p3d_song_addon, 201, 0) == 77);
    assert(call(ctx, p3d_song_title_part, 201, 0) == 77 && forwarded == 4);

    enable_songs(ctx);
    for (int n = 0; n < 44; n++)
        assert(MEM_U32(table + n * SONG_SIZE + SONG_FLAGS) == (n >= 1 && n <= 25 ? OTHER_FLAG | SONG_ADDON : OTHER_FLAG));
    // 201..225 are answered here; the neighbours (its DLC songs, the game's own songs) by the game.
    assert(call(ctx, p3d_song_available, 201, 0) == 1 && call(ctx, p3d_song_available, 225, 0) == 1);
    assert(call(ctx, p3d_song_addon, 225, 0) == 0 && forwarded == 4);
    assert(call(ctx, p3d_song_available, 226, 0) == 77 && call(ctx, p3d_song_addon, 200, 0) == 77);
    assert(call(ctx, p3d_song_addon, 101, 0) == 77 && forwarded == 7);

    MEM_U32(P3D_CONFIG_LANGUAGE) = 3;
    ctx->rbx = 0x5000, ctx->rsp = 0x20000;
    p3d_hook_init_resources(ctx);
    assert(requests == 2);
    found = 0; // the sheet is still loading: the game's own answer, asked again next time
    assert(call(ctx, p3d_song_title_part, 203, 0) == 77 && forwarded == 8);
    found = 1;
    const uint32_t part = (uint32_t)call(ctx, p3d_song_title_part, 203, 0);
    assert(part == (TITLE_PART_MARK | 3) && forwarded == 8);
    call(ctx, p3d_sprite_record, 0x1234, part);
    assert(ctx->rdi == 0x30000 && ctx->rsi == 3);
    call(ctx, p3d_sprite_record, 0x1234, 3);
    assert(ctx->rdi == 0x1234 && ctx->rsi == 3);
    ctx->rbx = 0x1234, ctx->rsi = part;
    p3d_other_game_sprite_part(ctx);
    assert(ctx->rbx == 0x30000 && ctx->rsi == 3);
    ctx->rbx = 0x1234, ctx->rsi = 64;
    p3d_other_game_sprite_part(ctx);
    assert(ctx->rbx == 0x1234 && ctx->rsi == 64);

    char *path = (char *)ctx->mem_base + 0x50000;
    ctx->r13 = 0x60000, ctx->rcx = 0x50000;
    strcpy(path, "dance/ui/telop/P3/artist_203.gnf");
    MEM_U32(ctx->r13 + 0x218) = 103;
    p3d_hook_telop_artist(ctx);
    assert(!strcmp(path, "dance/ui/telop/P3/artist_203.gnf"));
    MEM_U32(ctx->r13 + 0x218) = 203;
    p3d_hook_telop_artist(ctx);
    assert(!strcmp(path, "dance/ui/telop/P5/artist_203.gnf"));
    free(ctx->mem_base);
    puts("other game: song table, availability, titles and captions passed");
}
