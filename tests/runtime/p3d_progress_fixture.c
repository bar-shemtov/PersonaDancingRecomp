// SPDX-License-Identifier: GPL-2.0-only
// Synthetic tables and flags for the progress tools.
#include <assert.h>
#include "recomp_runtime.h"
#include "p3d_progress.c"
#include "ps4_game.c"

static int other_ready;
int p3d_other_game_ready(void) { return other_ready; }

#define STORE 0x20000ull
#define RECORDS 0x30000ull
#define ITEMS 0x40000ull
#define FLAGS 0x2000u

static uint32_t set_flags(GuestContext *ctx) {
    uint32_t n = 0;
    for (uint32_t i = 0; i < FLAGS / 32; i++) n += (uint32_t)__builtin_popcount(MEM_U32(STORE + 4 * i));
    return n;
}

static void act(GuestContext *ctx, int action) {
    assert(p3d_progress_request(action) == 1);
    p3d_progress_frame(ctx);
}

static void event(GuestContext *ctx, const Addresses *at, uint32_t i, uint32_t open) {
    const uint64_t record = at->events + EVENT_SIZE * (uint64_t)(at->first_event + i);
    MEM_U32(record) = open;
    MEM_U32(record + 4) = open + 0x100;
}

static void check_game(const char *title, uint32_t group) {
    const uint32_t partner_flags = group == 1 ? 0x1658 : 0x17b8, other_partners = group == 1 ? 0x17b8 : 0x1658;
    static GuestContext context;
    GuestContext *ctx = &context;
    memset(ctx, 0, sizeof *ctx);
    ps4_game_select(title);
    ctx->mem_size = 0xa00000;
    ctx->mem_base = calloc(1, ctx->mem_size);
    assert(ctx->mem_base);
    const Addresses *at = addresses();
    assert(at->group == group);

    // Before the game has made its store, nothing is read or written.
    g_ready = 0;
    assert(!p3d_progress_request(P3D_PROGRESS_SONGS));
    p3d_progress_save_ready();
    act(ctx, P3D_PROGRESS_SONGS);
    assert(!p3d_progress_song_open(ctx, 100 * group + 1));
    MEM_U64(ps4_game->flag_count - 8) = STORE;
    MEM_U32(ps4_game->flag_count) = FLAGS;

    // Songs: a switch. Only the title's own songs with a condition; no other flag changes.
    MEM_U32(at->song_rules) = 100 * group + 1;
    MEM_U32(at->song_rules + SONG_RULE_SIZE) = 100 * group + 2;
    MEM_U32(at->song_rules + SONG_RULE_SIZE + 4) = 8; // add-on
    act(ctx, P3D_PROGRESS_SONGS);
    assert(set_flags(ctx) == 1 && g_progress.songs_open);
    assert(p3d_progress_song_open(ctx, 100 * group + 1));
    assert(!p3d_progress_song_open(ctx, 100 * group + 2) && !p3d_progress_song_open(ctx, 100 * group + 3));
    // The other title's only with its files.
    MEM_U32(at->song_rules + 2 * SONG_RULE_SIZE) = 100 * (3 - group) + 1;
    assert(!p3d_progress_song_open(ctx, 100 * (3 - group) + 1));
    other_ready = 1;
    assert(p3d_progress_song_open(ctx, 100 * (3 - group) + 1));
    other_ready = 0;
    act(ctx, P3D_PROGRESS_SONGS);
    assert(!set_flags(ctx) && !p3d_progress_song_open(ctx, 100 * group + 1));

    // ALL NIGHT: one flag, a switch.
    act(ctx, P3D_PROGRESS_ALL_NIGHT);
    assert(set_flags(ctx) == 1 && flag(ctx, 0x160f) && g_progress.all_night);
    act(ctx, P3D_PROGRESS_ALL_NIGHT);
    assert(!set_flags(ctx) && !g_progress.all_night);

    // Partners: song 1 has two (bit 0 is "nobody"), song 2 is an add-on.
    MEM_U64(at->song_groups + 16 * group) = RECORDS;
    MEM_U32(at->song_groups + 16 * group + 8) = 3;
    MEM_U32(RECORDS + RECORD_SIZE + 0x30) = 0x13;
    MEM_U32(RECORDS + 2 * RECORD_SIZE + 0x30) = 0x7f;
    MEM_U32(RECORDS + 2 * RECORD_SIZE + 8) = 4;
    act(ctx, P3D_PROGRESS_PARTNERS);
    assert(set_flags(ctx) == 2 && flag(ctx, partner_flags + 8) && flag(ctx, partner_flags + 9));
    assert(g_progress.partners.have == 2 && g_progress.partners.all == 2);
    MEM_U64(at->song_groups + 16 * (3 - group)) = RECORDS;
    MEM_U32(at->song_groups + 16 * (3 - group) + 8) = 2;
    other_ready = 1;
    act(ctx, P3D_PROGRESS_PARTNERS);
    assert(set_flags(ctx) == 4 && flag(ctx, other_partners + 8) && g_progress.partners.all == 4);
    other_ready = 0;

    // Outfits: hair (category 3) 0 is this title's, 1 the other's, 2 for both, 3 unused, 4 an add-on.
    MEM_U64(at->items + 16 * 3) = ITEMS;
    MEM_U32(at->items + 16 * 3 + 8) = 5;
    const uint8_t titles[] = {(uint8_t)group, (uint8_t)(3 - group), 3, 3, 3};
    const uint32_t kinds[] = {0, 0, 0x20, 1, 4};
    for (int i = 0; i < 5; i++) MEM_U8(ITEMS + 0x3c * i) = titles[i], MEM_U32(ITEMS + 0x3c * i + 8) = kinds[i];
    MEM_U64(at->save) = 0x100, MEM_U32(0x120) = 0; // COLLECTION's characters
    act(ctx, P3D_PROGRESS_OUTFITS);
    assert(MEM_U32(0x120) == (group == 1 ? 0x4ffu : 0x6ff0000u));
    assert(set_flags(ctx) == 6 && flag(ctx, 0x300 + 0xf00) && flag(ctx, 0x300 + 0xf02));
    assert(g_progress.outfits.have == 2 && g_progress.outfits.all == 2);
    other_ready = 1;
    act(ctx, P3D_PROGRESS_OUTFITS);
    assert(MEM_U32(0x120) == 0x6ff04ffu);
    assert(set_flags(ctx) == 7 && flag(ctx, 0x300 + 0xf01) && g_progress.outfits.all == 3);
    other_ready = 0;

    // SOCIAL: a character with events 0 and 7 (its last), one of them seen already.
    memset(ctx->mem_base + STORE, 0, FLAGS / 8);
    event(ctx, at, 0, 0x1000), event(ctx, at, 7, 0x1007);
    flag_set(ctx, 0x1000, 1);
    act(ctx, P3D_PROGRESS_SOCIAL);
    assert(g_progress.unlocked.have == 2 && g_progress.unlocked.all == 2 && g_progress.seen.have == 1);
    assert(!flag(ctx, 0x1100) && flag(ctx, 0x1107)); // the seen one does not become new
    act(ctx, P3D_PROGRESS_SOCIAL_SEEN);
    assert(g_progress.seen.have == 2 && set_flags(ctx) == 2);
    for (uint32_t k = 1; k <= 4; k++) flag_set(ctx, 0x1007 + k, 1);
    act(ctx, P3D_PROGRESS_SOCIAL_RESET);
    assert(!g_progress.unlocked.have && set_flags(ctx) == 1 && flag(ctx, 0x100b)); // three belong to the character

    // With the other game's files its characters count too.
    const uint32_t other = at->first_event ? 0 : ALL_EVENTS - 1;
    MEM_U32(at->events + EVENT_SIZE * (uint64_t)other) = 0x1200;
    act(ctx, P3D_PROGRESS_SOCIAL);
    assert(g_progress.unlocked.all == 2);
    other_ready = 1;
    act(ctx, P3D_PROGRESS_SOCIAL);
    assert(g_progress.unlocked.all == 3 && flag(ctx, 0x1200));
    other_ready = 0;
    free(ctx->mem_base);
}

int main(void) {
    check_game("CUSA12636", 1);
    check_game("CUSA12380", 2);
    puts("progress tools: ok");
    return 0;
}
