// SPDX-License-Identifier: GPL-2.0-only
// The main menu changes its style while the game runs: how it leaves, waits and comes back.
#include <assert.h>
#define recomp_call_guest runtime_call_guest // the header's own needs the translated game
#include "recomp_runtime.h"
#undef recomp_call_guest
#define recomp_call_guest fixture_call_guest
static void fixture_call_guest(GuestContext *ctx, uint64_t address);
#include "p3d_style.c"
#include "ps4_game.c"

#define PIECE 0x4000ull
#define WIPE 0x5000ull

static int chosen, menu, look, settings_open;
static int alive[2], wipe_frames, stopped, sounds, sound_frames, opened, screens;

int p3d_title_chosen_look(void) { return chosen; }
int p3d_title_menu_look(void) { return menu; }
void p3d_title_set_look(int title) { look = title; }
void p3d_title_set_menu_look(int title) { assert(look == title), menu = title, look = 0; }
int ps4_settings_menu_is_open(void) { return settings_open; }

void orig_p3d_style_screen_task(GuestContext *ctx) { screens++, ctx->rax = 0, p3d_guest_return(ctx); }

static void fixture_call_guest(GuestContext *ctx, uint64_t address) {
    const StyleGame *g = style_game();
    const uint64_t a = ctx->rdi;
    assert(!(ctx->rsp & 15));
    ctx->rax = 0;
    if (address == g->task_data) ctx->rax = a;
    else if (address == g->task_find) ctx->rax = alive[a == g->pieces[1].name] ? PIECE + 0x100 * (a == g->pieces[1].name) : 0;
    else if (address == g->music_stop) assert(alive[0] && !stopped), stopped = 1;
    else if (address == g->sounds_load) assert(alive[0] && menu == chosen && wipe_frames == 3), sounds = menu;
    else if (address == g->sounds_loaded) ctx->rax = sounds && ++sound_frames == 2;
    else if (address == g->main_menu) {
        assert(sound_frames == 2 && !p3d_style_menu_return(ctx)); // nothing is left to change
        opened = (int)a + 1;
    } else {
        for (int i = 0; i < 2; i++) {
            if (address == g->pieces[i].create) assert(!alive[i] && look), alive[i] = look;
            else if (address == g->pieces[i].ready) ctx->rax = alive[i] != 0;
            else if (address == g->wipes[i].find) ctx->rax = WIPE + 0x100 * (uint64_t)i;
            else if (address == g->wipes[i].close) assert(look == (i ? 5 : 3)), ctx->rax = ++wipe_frames == 3;
            else continue;
            return;
        }
        assert(0);
    }
}

static void frame(GuestContext *ctx) {
    ctx->rsp = 0x8008;
    p3d_style_screen_task(ctx);
    assert(ctx->rsp == 0x8010 && !ctx->rax);
    for (int i = 0; i < 2; i++) // the pieces' own tasks
        if (alive[i] && MEM_U32(PIECE + 0x100 * (uint64_t)i) == PIECE_CLOSING) alive[i] = 0, MEM_U32(PIECE + 0x100 * (uint64_t)i) = 0;
}

// Runs the change to its end: the other style, then the main menu on that item.
static void changed(GuestContext *ctx, int to, int item) {
    for (int i = 0; !opened; i++) assert(i < 12), frame(ctx);
    assert(opened == item + 1 && menu == to && !look && alive[0] == to && alive[1] == to && sounds == to && stopped);
    assert(MEM_U32(WIPE + 0x100 * (to == 3)) == (to == 3 ? WIPE_END_P5 : WIPE_IDLE_P3)); // the one left behind
    assert(MEM_U32(WIPE + 0x100 * (to == 5)) == 5);
    opened = 0, frame(ctx);
    assert(!opened);
}

static void prepare(GuestContext *ctx, int from, int to) {
    menu = from, chosen = to, look = 0;
    alive[0] = alive[1] = from;
    MEM_U32(WIPE) = MEM_U32(WIPE + 0x100) = 5;
    wipe_frames = stopped = sounds = sound_frames = opened = settings_open = 0;
}

// What the main menu's update does with an item under the cursor. 1 when it leaves.
static int leaves(GuestContext *ctx, uint32_t item) {
    ctx->rax = 0, p3d_style_menu_confirm(ctx);
    if (!(ctx->rax & 0xff)) return 0;
    assert(p3d_style_menu_leaving());
    ctx->rax = item, p3d_style_menu_item(ctx);
    assert(!ctx->rax); // CONFIG and SYSTEM too
    ctx->rax = 0, p3d_style_menu_confirm(ctx);
    assert(!ctx->rax); // once
    ctx->rax = item, p3d_style_menu_leave(ctx);
    assert(ctx->rax == NO_SCREEN && !p3d_style_menu_leaving());
    return 1;
}

static void check_game(const char *title) {
    static GuestContext context;
    GuestContext *ctx = &context;
    memset(ctx, 0, sizeof *ctx);
    ctx->mem_size = 0x10000;
    ctx->mem_base = calloc(1, ctx->mem_size);
    assert(ctx->mem_base);
    ps4_game_select(title);
    for (int from = 3; from <= 5; from += 2) {
        const int to = 8 - from;
        // Nothing to change: the menu's own.
        prepare(ctx, from, from);
        assert(!leaves(ctx, 4));
        ctx->rax = 4, p3d_style_menu_item(ctx), p3d_style_menu_leave(ctx);
        ctx->rsp = 0x8008, ctx->rdi = 2;
        assert(ctx->rax == 4 && !p3d_style_menu_return(ctx) && ctx->rsp == 0x8008);
        frame(ctx);
        assert(alive[0] == from && !stopped);
        // An open menu, once the settings are closed. It comes back on the same item; QUIT is in one menu only.
        for (uint32_t item = 0; item <= 6; item++) {
            prepare(ctx, from, to), settings_open = 1;
            assert(!leaves(ctx, item));
            settings_open = 0;
            assert(leaves(ctx, item));
            changed(ctx, to, item > 5 ? 5 : (int)item);
        }
        // Coming back from another screen.
        prepare(ctx, from, to);
        ctx->rsp = 0x8008, ctx->rdi = 3;
        assert(p3d_style_menu_return(ctx) && ctx->rsp == 0x8010);
        changed(ctx, to, 3);
        // The settings change again meanwhile: this change ends first, the menu then makes the next one.
        prepare(ctx, from, to);
        ctx->rsp = 0x8008, ctx->rdi = 1;
        assert(p3d_style_menu_return(ctx) && g_change.next == to);
        frame(ctx), chosen = from, frame(ctx);
        assert(look == to);
        chosen = to, changed(ctx, to, 1);
    }
    free(ctx->mem_base);
}

int main(void) {
    check_game("CUSA12636");
    check_game("CUSA12380");
    assert(screens);
    puts("The main menu's change of style: ok");
    return 0;
}
