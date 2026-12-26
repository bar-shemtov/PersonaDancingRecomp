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
static uint32_t opened;
static int look; // the title whose menus are shown
int p3d_title_look(void) { return look; }
int p3d_progress_song_open(GuestContext *ctx, uint32_t song) { return song == opened; }
int p3d_dev_song_hidden(uint32_t song) { (void)song; return 0; }
uint64_t recomp_vm_alloc_named(GuestContext *ctx, size_t size, int prot, int flags, const char *name) { return 0x10000; }
void orig_p3d_mount_base_archives(GuestContext *ctx) { forwarded++; }
void orig_p3d_song_available(GuestContext *ctx) { forwarded++; }
void orig_p3d_song_addon(GuestContext *ctx) { forwarded++; }
void orig_p3d_song_title_part(GuestContext *ctx) { ctx->rax = 77, forwarded++; }
void orig_p3d_sprite_record(GuestContext *ctx) { forwarded++; }
void orig_p3d_item_owned(GuestContext *ctx) { ctx->rax = 0, forwarded++; }
void orig_p3d_saved_costume(GuestContext *ctx) { ctx->rax = 0x1234, forwarded++; }
void orig_p3d_saved_hair(GuestContext *ctx) { ctx->rax = 0x3234, forwarded++; }
static const char *own_archive;
static int own_sheets;
static void fixture_call_guest(GuestContext *ctx, uint64_t address) {
    assert(!(ctx->rsp & 15));
    const char *memory = (const char *)ctx->mem_base;
    if (address == g_other->resource_find) {
        assert(!strcmp(memory + ctx->rdi, OTHER_TITLE_SHEET));
        ctx->rax = found ? 0x30000 : 0;
    } else if (address == g_other->default_costume) {
        ctx->rax = 0x1100 + ctx->rdi % 100;
    } else if (address == g_other->resource_file) {
        assert(!strcmp(memory + ctx->rcx, init_path) && ctx->rdi == 0x5000);
        requests++;
    } else if (!strcmp(memory + ctx->rcx, own_archive)) {
        // Last, with the other look: the own title sheet under the name the other menus ask for.
        const char *own = g_other->group == 2 ? "MUSIC_TITLE_P3" : "MUSIC_TITLE_P5";
        assert(address == g_other->resource_member && !strcmp(memory + ctx->rdx, g_other->title_sheet));
        assert(!strcmp((g_other->group == 2 ? kPackP3 : kPackP5)[ctx->r8].name, own) && ctx->rsi == GROUP_PICTURES);
        own_sheets++;
    } else {
        const PackFile *file = &g_other->pack[ctx->r8];
        const char *name = strcmp(file->name, g_other->title_sheet) ? file->name : OTHER_TITLE_SHEET;
        assert(address == g_other->resource_member && !strcmp(memory + ctx->rcx, g_other->archive_name));
        assert((int)ctx->r8 == requests - 1 && !strcmp(memory + ctx->rdx, name) && ctx->rsi == file->group);
        requests++;
    }
}

static uint64_t call(GuestContext *ctx, void (*fn)(GuestContext *), uint32_t rdi, uint32_t rsi) {
    ctx->rsp = 0x20008;
    ctx->rdi = rdi, ctx->rsi = rsi, ctx->rax = 77;
    fn(ctx);
    return ctx->rax;
}

static void check_game(const char *title, uint32_t first, uint32_t flag, const char *init, char own_digit, char other) {
    static GuestContext context;
    GuestContext *ctx = &context;
    memset(ctx, 0, sizeof *ctx);
    forwarded = requests = g_songs_enabled = 0, found = 1, g_names = g_title_sheet = 0;
    init_path = init;
    own_archive = first == 200 ? "COMMON_ARC_P3" : "COMMON_ARC_P5";
    own_sheets = 0;
    look = first == 200 ? 3 : 5;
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

    // Outfits without the other game's files: its main dancers get the default, the save is not asked.
    forwarded = 0;
    ctx->rax = 5, ctx->rcx = 6, ctx->rbx = 7;
    p3d_hook_outfits_eax(ctx), p3d_hook_outfits_ecx(ctx), p3d_hook_outfits_ebx(ctx);
    assert(ctx->rax == 5 && ctx->rcx == 6 && ctx->rbx == 7);
    assert(call(ctx, p3d_saved_costume, first + 8, 0) == 0x1108 && call(ctx, p3d_saved_hair, first + 1, 0) == HAIR_DEFAULT);
    assert(!forwarded && call(ctx, p3d_saved_costume, first + 9, 0) == 0x1234 && call(ctx, p3d_saved_hair, 301 - first, 0) == 0x3234);
    forwarded = 4;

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

    opened = 300 - first + 1; // the progress tools' switch for the game's own songs
    assert(call(ctx, p3d_song_available, opened, 0) == 1 && forwarded == 7);
    opened = 0;

    MEM_U32(g_other->language) = 3;
    ctx->rbx = 0x5000, ctx->rsp = 0x20000;
    p3d_hook_init_resources(ctx);
    int files = 0;
    while (g_other->pack[files].name) files++;
    assert(files == (first == 200 ? 17 : 5) && requests == 1 + files && !own_sheets);
    // The other title's menus also need the own title sheet; without the other game nothing is requested.
    g_songs_enabled = requests = 0;
    p3d_hook_init_resources(ctx);
    assert(!requests);
    look = 8 - look, g_songs_enabled = 1;
    p3d_hook_init_resources(ctx);
    assert(requests == 1 + files && own_sheets == 1);
    look = 8 - look;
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

    // Items: {title, flags, add-on}; only the other title's usable items without an add-on are given.
    const uint64_t items = 0x70000;
    const uint32_t own = 3 - g_other->group, wants = g_other->group == 2 ? 9 : 1;
    MEM_U64(g_other->items + 16) = items, MEM_U32(g_other->items + 24) = 300;
    const struct { uint32_t title, flags, addon, owned; } item[] = {
        {g_other->group, 0, 0, 1}, {g_other->group, 0x40, 0, 1}, {g_other->group, ITEM_UNUSED, 0, 0},
        {g_other->group, ITEM_IS_DLC, wants, 0}, {own, 0, 0, 0}, {3, 0, 0, 0}};
    for (uint32_t i = 0; i < 6; i++) {
        MEM_U8(items + i * ITEM_SIZE) = (uint8_t)item[i].title;
        MEM_U32(items + i * ITEM_SIZE + ITEM_FLAGS) = item[i].flags;
        MEM_U32(items + i * ITEM_SIZE + ITEM_ADDON) = item[i].addon;
        assert(call(ctx, p3d_item_owned, 0x1000 | i, 0) == item[i].owned && (item[i].owned || ctx->rsp == 0x20008));
    }
    assert(call(ctx, p3d_item_owned, 0x1fff, 0) == 0 && call(ctx, p3d_item_owned, 0x7000, 0) == 0);
    p3d_hook_outfits_eax(ctx), p3d_hook_outfits_ecx(ctx), p3d_hook_outfits_ebx(ctx);
    assert((uint32_t)ctx->rax > 8 && (uint32_t)ctx->rcx > 8 && (uint32_t)ctx->rbx > 8);
    assert(call(ctx, p3d_saved_costume, first + 8, 0) == 0x1234);

    // Add-on slots: the game's own are kept, the other game's are filled from a model of the same kind.
    for (uint32_t n = 1; n < ADDON_COUNT; n++) {
        const int empty = g_other->group == 2 ? (n >= 9 && n <= 22) || n == 67 || n == 69 : n <= 8 || n == 66 || n == 68;
        for (int l = 0; l < 5 && !empty; l++) {
            const uint64_t slot = g_other->addons[l] + n * ADDON_SIZE;
            MEM_U64(slot) = 0x9000, MEM_U32(slot + 8) = n < 23 ? 1 : n > 67 ? 4 : n > 65 ? 3 : 2;
            MEM_U32(slot + 0xc) = 0xa0000 | (0x1910 + n), MEM_U64(slot + 0x10) = 0xa000 + l;
        }
        if (empty && n < 23) { // one costume each
            const uint64_t record = items + (100 + n) * ITEM_SIZE;
            MEM_U32(record + ITEM_FLAGS) = ITEM_IS_DLC, MEM_U32(record + ITEM_ADDON) = n;
        }
    }
    add_addon_slots(ctx);
    for (uint32_t n = 1; n < ADDON_COUNT; n++) {
        char name[16];
        snprintf(name, sizeof name, "DLCD%05u", n);
        for (int l = 0; l < 5; l++) {
            const uint64_t slot = g_other->addons[l] + n * ADDON_SIZE;
            assert(MEM_U64(slot) == 0x9000 || !strcmp((char *)ctx->mem_base + MEM_U64(slot), name));
            assert(MEM_U32(slot + 8) == (n < 23 ? 1u : n > 67 ? 4u : n > 65 ? 3u : 2u));
            assert(MEM_U32(slot + 0xc) == (0xa0000u | (0x1910 + n)) && MEM_U64(slot + 0x10) == 0xa000u + l);
        }
    }
    const uint64_t filled = g_other->addons[4] + wants * ADDON_SIZE;
    assert(MEM_U64(filled + 0x28) == 2 && MEM_U16(MEM_U64(filled + 0x20)) == 0x1003);
    assert(MEM_U16(MEM_U64(filled + 0x20) + 2) == 0x1000 + 100 + wants);

    char *path = (char *)ctx->mem_base + 0x50000;
    ctx->r13 = 0x60000, ctx->rcx = 0x50000;
    snprintf(path, 64, "dance/ui/telop/P%c/artist_203.gnf", own_digit);
    MEM_U32(ctx->r13 + 0x218) = 300 - first + 3;
    p3d_hook_telop_artist(ctx);
    assert(path[16] == own_digit);
    MEM_U32(ctx->r13 + 0x218) = first + 3;
    p3d_hook_telop_artist(ctx);
    assert(path[16] == other && !strcmp(path + 17, "/artist_203.gnf"));
    free(ctx->mem_base);
}

int main(void) {
    check_game("CUSA12636", 200, 0x80, "mainmenu/G_init_P5.bin", '3', '5');
    check_game("CUSA12380", 100, 0x40, "mainmenu/G_init_P3.bin", '5', '3');
    puts("other game: song table, availability, titles, captions, outfits and add-ons passed in both directions");
}
