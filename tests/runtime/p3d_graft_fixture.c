// SPDX-License-Identifier: GPL-2.0-only
// Which version of the song display and the message windows runs, and what an event exchanges.
#include <assert.h>
#define recomp_call_guest runtime_call_guest // the header's own need the translated game
#define recomp_dispatch runtime_dispatch
#include "recomp_runtime.h"
#undef recomp_call_guest
#undef recomp_dispatch
#define recomp_call_guest fixture_call_guest
#define recomp_dispatch fixture_dispatch
static void fixture_call_guest(GuestContext *ctx, uint64_t address);
static void fixture_dispatch(GuestContext *ctx, uint64_t address);
#include "p3d_graft.c"
#include "ps4_game.c"

#define TASK 0x1000ull
#define DATA 0x2000ull
#define LISTS 0x3000ull
#define BASE 0x1000000ull

static int ready, own;
static uint64_t copied;
int p3d_other_game_ready(void) { return ready; }

static void fixture_call_guest(GuestContext *ctx, uint64_t address) {
    assert(address == game()->task_data && ctx->rdi == TASK && !(ctx->rsp & 15));
    ctx->rax = DATA;
}
static void fixture_dispatch(GuestContext *ctx, uint64_t address) {
    assert(ctx->rsp == 0x8008 && ctx->rdi == TASK); // the call as it was made
    copied = address - BASE;
    if (copied == game()->copied[MESSAGE_LOAD]) ctx->rax = (uint64_t)-1, MEM_U32(DATA) = 4;
}
#define OWN(name) void orig_##name(GuestContext *ctx) { assert(ctx->rsp == 0x8008); own++; }
OWN(p3d_message_window) OWN(p3d_message_back) OWN(p3d_message_front) OWN(p3d_song_load) OWN(p3d_song_combo_effect)
OWN(p3d_song_combo_number) OWN(p3d_song_combo_word) OWN(p3d_song_draw_back) OWN(p3d_song_draw_front)
void orig_p3d_message_load(GuestContext *ctx) {
    own++;
    ctx->rax = (uint64_t)-1, MEM_U32(DATA) = 4;
}

static uint64_t run(GuestContext *ctx, Original *function) {
    own = 0, copied = 0;
    ctx->rsp = 0x8008, ctx->rdi = TASK, ctx->rax = 0;
    function(ctx);
    assert(own + (copied != 0) == 1);
    return copied;
}

static void check(GuestContext *ctx, int title) {
    const Game *g = game();
    assert(g->title == title);
    const uint32_t own_song = title == 3 ? 125 : 225, other_song = title == 3 ? 201 : 101;
    const Kind *mine = kKinds[title == 5], *others = kKinds[title != 5];
    MEM_U64(g->window_kinds) = LISTS, MEM_U64(LISTS) = LISTS + 16, MEM_U32(LISTS + 8) = KINDS;
    memcpy(ctx->mem_base + LISTS + 16, mine, sizeof kKinds[0]);
    MEM_U64(g->text_colors) = LISTS + 0x100, MEM_U64(LISTS + 0x100) = LISTS + 0x110;
    MEM_U64(LISTS + 0x110) = LISTS + 0x120, MEM_U32(LISTS + 0x118) = MESSAGE_COLORS;
    memset(ctx->mem_base + g->message_colors[0], 3, MESSAGE_COLORS * 4);
    memset(ctx->mem_base + g->message_colors[1], 5, MESSAGE_COLORS * 4);
    memset(ctx->mem_base + LISTS + 0x120, title, MESSAGE_COLORS * 4);

    // Without the copy or the other game's files everything is the game's own.
    ready = 1, recomp_graft_base = 0;
    MEM_U32(DATA + SONG) = other_song;
    assert(!run(ctx, p3d_song_load) && !run(ctx, p3d_song_draw_back) && !p3d_graft_song_title());
    assert(!run(ctx, p3d_message_load) && ctx->rax == (uint64_t)-1 && !p3d_graft_title(g->copied[SONG_LOAD]));
    p3d_graft_event(ctx, 8 - title);
    assert(!run(ctx, p3d_message_window) && MEM_U64(LISTS + 24) == mine[0].size);

    recomp_graft_base = BASE, ready = 0;
    assert(!run(ctx, p3d_song_load));
    ready = 1;
    assert(run(ctx, p3d_song_load) == g->copied[SONG_LOAD] && p3d_graft_song_title() == 8 - title);
    Original *const drawn[] = {p3d_song_combo_effect, p3d_song_combo_number, p3d_song_combo_word, p3d_song_draw_back,
                               p3d_song_draw_front};
    for (int i = 0; i < 5; i++) assert(run(ctx, drawn[i]) == g->copied[SONG_COMBO_EFFECT + i]);
    MEM_U32(DATA + SONG) = own_song;
    assert(!run(ctx, p3d_song_load));
    for (int i = 0; i < 5; i++) assert(!run(ctx, drawn[i]));
    assert(p3d_graft_title(BASE + g->copied[SONG_LOAD]) == 8 - title && !p3d_graft_title(BASE + g->copied_end) &&
           !p3d_graft_title(0x189000));

    // Boot: the task loads the own pictures, then the other title's, and ends once.
    assert(!run(ctx, p3d_message_load) && ctx->rax == 0 && MEM_U32(DATA) == 0);
    assert(run(ctx, p3d_message_load) == g->copied[MESSAGE_LOAD] && ctx->rax == (uint64_t)-1);
    assert(!g_messages_of_other);

    assert(!run(ctx, p3d_message_window));
    for (int i = 0; i < 2; i++) { // an event of the other title, the next one of the same, then SOCIAL is left
        p3d_graft_event(ctx, 8 - title);
        for (int k = 0; k < KINDS; k++)
            assert(MEM_U64(LISTS + 24 + 16 * (uint64_t)k) == others[k].size &&
                   MEM_U64(LISTS + 16 + 16 * (uint64_t)k) == BASE + others[k].function);
        assert(ctx->mem_base[LISTS + 0x120] == 8 - title && ctx->mem_base[LISTS + 0x120 + MESSAGE_COLORS * 4 - 1] == 8 - title);
        assert(run(ctx, p3d_message_window) == g->copied[MESSAGE_WINDOW]);
        assert(run(ctx, p3d_message_back) == g->copied[MESSAGE_BACK] && run(ctx, p3d_message_front) == g->copied[MESSAGE_FRONT]);
    }
    p3d_graft_event(ctx, title);
    assert(!run(ctx, p3d_message_window) && !memcmp(ctx->mem_base + LISTS + 16, mine, sizeof kKinds[0]));
    p3d_graft_event(ctx, 0);
    assert(!run(ctx, p3d_message_window) && ctx->mem_base[LISTS + 0x120] == title);
}

int main(void) {
    GuestContext ctx = {0};
    ctx.mem_size = 0xa00000;
    ctx.mem_base = calloc(1, ctx.mem_size);
    ps4_game_select("CUSA12636"), check(&ctx, 3);
    recomp_graft_base = 0, g_song = g_event = 0;
    ps4_game_select("CUSA12380"), check(&ctx, 5);
    puts("the song's display and the message windows follow the song's and the event's title");
    return 0;
}
