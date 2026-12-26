// SPDX-License-Identifier: GPL-2.0-only
// Synthetic song tables and paths for the hooks that add the other game's songs.
#include <assert.h>
#define recomp_call_guest runtime_call_guest // the header's own needs the translated game
#include "recomp_runtime.h"
#undef recomp_call_guest
#define recomp_call_guest fixture_call_guest
static void fixture_call_guest(GuestContext *ctx, uint64_t address);
#include "p3d_other_game.c"
#include "ps4_game.c"

static const char *init_path;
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
    if (address == g_other->resource_find) {
        assert(!strcmp(memory + ctx->rdi, "MUSIC_TITLE_OTHER"));
        ctx->rax = found ? 0x30000 : 0;
    } else if (address == g_other->resource_file) {
        assert(!strcmp(memory + ctx->rcx, init_path) && ctx->rdi == 0x5000);
        requests++;
    } else {
        assert(address == g_other->resource_member && !strcmp(memory + ctx->rcx, "COMMON_ARC_OTHER") && ctx->r8 == g_other->title_sheet_index);
        requests++;
    }
}

static uint64_t call(GuestContext *ctx, void (*fn)(GuestContext *), uint32_t rdi, uint32_t rsi) {
    ctx->rsp = 0x20008;
    ctx->rdi = rdi, ctx->rsi = rsi, ctx->rax = 77;
    fn(ctx);
    return ctx->rax;
}

static void check_game(const char *title, uint32_t first, uint32_t flag, const char *init, char own, char other) {
    static GuestContext context;
    GuestContext *ctx = &context;
    memset(ctx, 0, sizeof *ctx);
    forwarded = requests = g_songs_enabled = 0, found = 1, g_names = g_title_sheet = 0;
    init_path = init;
    ps4_game_select(title);
    ctx->mem_size = 0xa00000;
    ctx->mem_base = calloc(1, ctx->mem_size);
    assert(ctx->mem_base);
    // Without the other game's folder every hook leaves the game alone.
    p3d_mount_base_archives(ctx);
    assert(g_other->group * 100 == first);
    p3d_hook_init_resources(ctx);
    assert(forwarded == 1 && !requests && !g_songs_enabled);
    assert(call(ctx, p3d_song_available, first + 1, 0) == 77 && call(ctx, p3d_song_addon, first + 1, 0) == 77);
    assert(call(ctx, p3d_song_title_part, first + 1, 0) == 77 && forwarded == 4);

    const uint64_t table = 0x40000;
    for (int language = 0; language < SONG_LANGUAGES; language++) {
        MEM_U64(g_other->song_groups + 64ULL * language + 16 * g_other->group) = table;
        MEM_U32(g_other->song_groups + 64ULL * language + 16 * g_other->group + 8) = 44;
    }
    for (int n = 0; n < 44; n++) MEM_U32(table + n * SONG_SIZE + SONG_FLAGS) = flag;

    enable_songs(ctx);
    for (int n = 0; n < 44; n++)
        assert(MEM_U32(table + n * SONG_SIZE + SONG_FLAGS) == (n >= 1 && n <= 25 ? flag | SONG_ADDON : flag));
    // first + 1..25 are answered here; the neighbours (its DLC songs, the game's own songs) by the game.
    assert(call(ctx, p3d_song_available, first + 1, 0) == 1 && call(ctx, p3d_song_available, first + 25, 0) == 1);
    assert(call(ctx, p3d_song_addon, first + 25, 0) == 0 && forwarded == 4);
    assert(call(ctx, p3d_song_available, first + 26, 0) == 77 && call(ctx, p3d_song_addon, first + 0, 0) == 77);
    assert(call(ctx, p3d_song_addon, 300 - first + 1, 0) == 77 && forwarded == 7);

    MEM_U32(g_other->language) = 3;
    ctx->rbx = 0x5000, ctx->rsp = 0x20000;
    p3d_hook_init_resources(ctx);
    assert(requests == 2);
    found = 0; // the sheet is still loading: the game's own answer, asked again next time
    assert(call(ctx, p3d_song_title_part, first + 3, 0) == 77 && forwarded == 8);
    found = 1;
    const uint32_t part = (uint32_t)call(ctx, p3d_song_title_part, first + 3, 0);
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
    snprintf(path, 64, "dance/ui/telop/P%c/artist_203.gnf", own);
    MEM_U32(ctx->r13 + 0x218) = 300 - first + 3;
    p3d_hook_telop_artist(ctx);
    assert(path[16] == own);
    MEM_U32(ctx->r13 + 0x218) = first + 3;
    p3d_hook_telop_artist(ctx);
    assert(path[16] == other && !strcmp(path + 17, "/artist_203.gnf"));
    free(ctx->mem_base);
}

int main(void) {
    check_game("CUSA12636", 200, 0x80, "mainmenu/G_init_P5.bin", '3', '5');
    check_game("CUSA12380", 100, 0x40, "mainmenu/G_init_P3.bin", '5', '3');
    puts("other game: song table, availability, titles and captions passed in both directions");
}
