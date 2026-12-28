// SPDX-License-Identifier: GPL-2.0-only
// SOCIAL's boards: Square changes to the other title's, Circle there puts the menus' own style back first.
#include <assert.h>
#define recomp_call_guest runtime_call_guest // the header's own needs the translated game
#include "recomp_runtime.h"
#undef recomp_call_guest
#define recomp_call_guest fixture_call_guest
static void fixture_call_guest(GuestContext *ctx, uint64_t address);
#include "p3d_style.c"
#include "p3d_social.c"
#include "ps4_game.c"

#define TASK 0x1000ull
#define DATA 0x2000ull
#define PIECE 0x4000ull // task and data of piece i at + 0x100 * i
#define WIPE 0x5000ull
#define PADS 0x6000ull
#define PAD 0x6100ull
#define PRESSED (PAD + PAD_PRESSED)

static int ready, menu, look, wipe_frames, legend, frames, closing, menu_opened;
static int alive[2], drawn; // the style of each piece, 0 when there is none; what the game last ran as
static uint32_t seen_pressed;

int p3d_other_game_ready(void) { return ready; }
void p3d_graft_event(GuestContext *ctx, int title) { assert(ctx && !title); }
int p3d_title_menu_look(void) { return menu; }
int p3d_title_look(void) { return look ? look : menu; }
void p3d_title_set_look(int title) { look = title; }
// The main menu's own change is in p3d_style_fixture.c.
int p3d_title_chosen_look(void) { return menu; }
void p3d_title_set_menu_look(int title) { assert(!title); }
int ps4_settings_menu_is_open(void) { return 0; }
void orig_p3d_style_screen_task(GuestContext *ctx) { assert(!ctx); }

static void fixture_call_guest(GuestContext *ctx, uint64_t address) {
    const Game *g = game();
    const StyleGame *style = style_game();
    const uint64_t a = ctx->rdi;
    assert(!(ctx->rsp & 15));
    ctx->rax = 0;
    if (address == g->task_data) ctx->rax = a == TASK ? DATA : a;
    else if (address == style->task_find) ctx->rax = alive[a == style->pieces[1].name] ? PIECE + 0x100 * (a == style->pieces[1].name) : 0;
    else if (address == g->pads_off) ctx->rax = 0;
    else if (address == g->pad_first) ctx->rax = PAD - 0x80; // another pad comes first
    else if (address == g->pad_next) ctx->rax = a == PAD - 0x80 ? PAD : 0;
    else if (address == g->pad_data) ctx->rax = a;
    else if (address == g->legend_add) ctx->rax = a == 0 && ctx->rsi == LEGEND_SQUARE && !legend ? legend = 1 : ctx->rsi == LEGEND_CIRCLE;
    else if (address == g->legend_remove) assert(ctx->rsi == LEGEND_CIRCLE && legend);
    else if (address == g->main_menu) assert(!p3d_social_closing(ctx) && !look), menu_opened = (int)a;
    else {
        for (int i = 0; i < 2; i++) {
            if (address == style->pieces[i].create) assert(!alive[i]), alive[i] = p3d_title_look(), MEM_U32(PIECE + 0x100 * (uint64_t)i) = 0;
            else if (address == style->pieces[i].ready) ctx->rax = alive[i] != 0;
            else if (address == style->wipes[i].find) ctx->rax = WIPE + 0x100 * (uint64_t)i;
            else if (address == style->wipes[i].close) {
                assert(a == WIPE_FRAMES && p3d_title_look() == (i ? 5 : 3));
                ctx->rax = ++wipe_frames == 3;
            } else continue;
            return;
        }
        assert(0);
    }
}

// The screen: Circle on the list closes it and calls the main menu.
void orig_p3d_social_task(GuestContext *ctx) {
    assert(ctx->rdi == TASK && ctx->rsp == 0x8008);
    frames++, drawn = p3d_title_look();
    seen_pressed = MEM_U32(PRESSED);
    if (MEM_U32(DATA + DATA_STATE) == STATE_SHOWN && MEM_U32(DATA + DATA_BOARD) == BOARD_CHARACTERS && seen_pressed & PRESSED_CANCEL)
        MEM_U32(DATA + DATA_STATE) = 3, closing = 2;
    ctx->rax = 0;
    if (closing && !--closing) {
        ctx->rsp = 0x7ff8, ctx->rdi = 2;
        menu_opened = p3d_social_closing(ctx) ? 0 : 1;
        if (!menu_opened) assert(ctx->rsp == 0x8000);
        ctx->rax = (uint64_t)-1;
    }
    p3d_guest_return(ctx);
    ctx->rsp = 0x8010;
}

static void frame(GuestContext *ctx, uint32_t pressed) {
    MEM_U32(PRESSED) = pressed;
    ctx->rsp = 0x8008, ctx->rdi = TASK;
    p3d_social_task(ctx);
    assert(ctx->rsp == 0x8010 && MEM_U32(PRESSED) == pressed && !g_switch.in_task);
    for (int i = 0; i < 2; i++) // the pieces' own tasks
        if (alive[i] && MEM_U32(PIECE + 0x100 * (uint64_t)i) == PIECE_CLOSING) alive[i] = 0;
}

static void show_list(GuestContext *ctx) {
    MEM_U32(DATA + DATA_STATE) = STATE_SHOWN, MEM_U32(DATA + DATA_BOARD) = BOARD_CHARACTERS;
    MEM_U32(WIPE) = MEM_U32(WIPE + 0x100) = 5, wipe_frames = 0, legend = 0, menu_opened = 0;
}

// Until the wipe has closed the game's screen must not run.
static void exchanged(GuestContext *ctx, int from, int to) {
    const int before = frames;
    for (int i = 0; g_switch.step != STEP_NONE; i++) {
        assert(i < 10 && frames == before);
        frame(ctx, 0);
    }
    assert(wipe_frames == 3 && alive[0] == to && alive[1] == to && frames == before + 1);
    // The style left behind draws nothing.
    assert(MEM_U32(WIPE + 0x100 * (from == 5)) == (from == 5 ? WIPE_END_P5 : WIPE_IDLE_P3));
    assert(MEM_U32(WIPE + 0x100 * (to == 5)) == 5);
}

static void check_game(const char *title) {
    static GuestContext context;
    GuestContext *ctx = &context;
    memset(ctx, 0, sizeof *ctx);
    ctx->mem_size = 0xa00000;
    ctx->mem_base = calloc(1, ctx->mem_size);
    assert(ctx->mem_base);
    ps4_game_select(title);
    MEM_U64(game()->pads) = PADS, MEM_U64(PADS) = PAD;
    MEM_U64(PAD - 0x80) = 1;

    for (menu = 3; menu <= 5; menu += 2) {
        const int other = 8 - menu;
        look = 0, alive[0] = alive[1] = menu;
        // Without the other game's files Square is the game's.
        ready = 0, show_list(ctx);
        frame(ctx, PRESSED_SWITCH);
        assert(seen_pressed == PRESSED_SWITCH && !legend && g_switch.step == STEP_NONE);
        // A character is open, or a notice comes first: also the game's.
        ready = 1;
        MEM_U32(DATA + DATA_BOARD) = BOARD_CHARACTERS + 4, frame(ctx, PRESSED_SWITCH);
        assert(seen_pressed == PRESSED_SWITCH && !legend);
        show_list(ctx), MEM_U8(DATA + DATA_NOTICE) = 1, frame(ctx, PRESSED_SWITCH);
        assert(seen_pressed == PRESSED_SWITCH && !legend);
        MEM_U8(DATA + DATA_NOTICE) = 0;

        // To the other title's board.
        frame(ctx, PRESSED_SWITCH);
        assert(legend && seen_pressed == PRESSED_CANCEL && g_switch.step == STEP_CLOSING);
        MEM_U32(DATA + 0x100) = 7;
        frame(ctx, 0);
        assert(g_switch.step == STEP_EXCHANGE && !menu_opened);
        exchanged(ctx, menu, other);
        assert(drawn == other && !MEM_U32(DATA + 0x100) && !MEM_U32(DATA + DATA_STATE));
        // And back.
        show_list(ctx), frame(ctx, PRESSED_SWITCH), frame(ctx, 0), exchanged(ctx, other, menu);
        assert(drawn == menu);
        // Circle on the menus' own board is the game's.
        show_list(ctx), frame(ctx, PRESSED_CANCEL), frame(ctx, 0);
        assert(menu_opened == 1 && g_switch.step == STEP_NONE);
        // On the other one, the menus' style first.
        show_list(ctx), frame(ctx, PRESSED_SWITCH), frame(ctx, 0), exchanged(ctx, menu, other);
        show_list(ctx), frame(ctx, PRESSED_CANCEL), frame(ctx, 0);
        assert(!menu_opened && look == other);
        exchanged(ctx, other, menu);
        assert(menu_opened == 2 && !look);
    }
    free(ctx->mem_base);
}

int main(void) {
    check_game("CUSA12636");
    check_game("CUSA12380");
    puts("SOCIAL with both titles' boards: ok");
    return 0;
}
