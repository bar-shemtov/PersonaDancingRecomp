// SPDX-License-Identifier: GPL-2.0-only
// The menus' music and sounds of the chosen look, and the protagonist beside SOCIAL's choices.
#include <assert.h>
#define recomp_call_guest runtime_call_guest // the header's own needs the translated game
#include "recomp_runtime.h"
#undef recomp_call_guest
#define recomp_call_guest fixture_call_guest
static void fixture_call_guest(GuestContext *ctx, uint64_t address);
#include "p3d_title_media.c"
#include "ps4_game.c"

#define NAMES 0x10000ull
static int look, files, japanese, playing, loaded = 1, created, destroyed, requested;

int p3d_title_menu_look(void) { return look; }
uint64_t recomp_graft_base;
static int event_title;
void p3d_graft_event(GuestContext *ctx, int title) { assert(ctx); event_title = title; }
int p3d_other_game_ready(void) { return files; }
uint64_t recomp_vm_alloc_named(GuestContext *ctx, size_t size, int prot, int flags, const char *name) { return NAMES; }

static const char *text(GuestContext *ctx, uint64_t at) { return (const char *)(ctx->mem_base + at); }

static void fixture_call_guest(GuestContext *ctx, uint64_t address) {
    const Game *g = game();
    assert(!(ctx->rsp & 15));
    if (address == g->flag) ctx->rax = (uint64_t)japanese;
    else if (address == g->sheet_load) {
        char path[64];
        snprintf(path, sizeof path, "sound%s/comse/p%dd_comse.acb", japanese ? "_JP" : "", look);
        assert(!strcmp(text(ctx, ctx->rdi), path));
        ctx->rax = 0x700;
    } else if (address == g->player_create) {
        assert(ctx->rcx == 0x700 && !strcmp(text(ctx, ctx->rdi), SOUND_PLAYER));
        ctx->rax = 0x800, created++;
    } else if (address == g->player_destroy) assert(ctx->rdi == 0x800), destroyed++;
    else if (address == g->player_ready) assert(ctx->rdi == 0x800), ctx->rax = (uint64_t)playing;
    else if (address == g->resource_file) assert(ctx->rdi == 0x900 && !strcmp(text(ctx, ctx->rcx), g->archive)), requested++;
    else if (address == g->resource_member)
        assert(ctx->rdi == 0x900 && ctx->r8 == g->hero_member && !strcmp(text(ctx, ctx->rcx), g->archive_name)), requested++;
    else if (address == g->resource_list) ctx->rax = 0x900;
    else if (address == g->resource_find) {
        assert(ctx->rdi == 0x900 && !strcmp(text(ctx, ctx->rsi), g->hero_name));
        ctx->rax = loaded ? 0xa00 : 0;
    } else assert(address == g->player_range);
}

static void check_game(const char *title, int number) {
    static GuestContext context;
    GuestContext *ctx = &context;
    memset(ctx, 0, sizeof *ctx);
    g_names = g_sounds = 0, g_event_title = g_hero_requested = created = destroyed = requested = 0;
    ctx->mem_size = 0x40000;
    ctx->mem_base = calloc(1, ctx->mem_size);
    assert(ctx->mem_base);
    ps4_game_select(title);
    ctx->rsp = 0x8008;
    char *paths = (char *)ctx->mem_base + 0x2000, expected[64];
    snprintf(paths, 64, "sound_JP/bgm/p%dd_bgm.acb", number), snprintf(paths + 64, 64, "sound_JP/bgm/p%dd_bgm.awb", number);

    // The game's own menus: nothing changes.
    look = number, files = 1, japanese = 0;
    ctx->rdi = 0x2000, ctx->rsi = 0x2040;
    p3d_hook_menu_music(ctx), p3d_hook_menu_sounds(ctx);
    ctx->rbx = MENU_SOUNDS, p3d_hook_menu_sound_play(ctx);
    assert(ctx->rdi == 0x2000 && ctx->rsi == 0x2040 && !created);

    // The other look: its music, the same folder; the game's own strings stay.
    look = 8 - number;
    p3d_hook_menu_music(ctx);
    snprintf(expected, sizeof expected, "sound_JP/bgm/p%dd_bgm.acb", look);
    assert(!strcmp(text(ctx, ctx->rdi), expected) && paths[14] == '0' + number);
    snprintf(expected, sizeof expected, "sound_JP/bgm/p%dd_bgm.awb", look);
    assert(!strcmp(text(ctx, ctx->rsi), expected));
    p3d_hook_menu_sounds(ctx);
    japanese = 1;
    p3d_hook_menu_sounds(ctx); // again after the voices were changed
    assert(created == 2 && destroyed == 1 && ctx->rsp == 0x8008);
    // Its clicks once they are loaded; other groups stay with the game.
    ctx->rdi = 0x3000, p3d_hook_menu_sound_play(ctx);
    assert(ctx->rdi == 0x3000);
    playing = 1, p3d_hook_menu_sound_play(ctx);
    assert(!strcmp(text(ctx, ctx->rdi), SOUND_PLAYER));
    ctx->rdi = 0x3000, ctx->rbx = 2, p3d_hook_menu_sound_play(ctx);
    assert(ctx->rdi == 0x3000);
    playing = 0;

    // The protagonist: only in the other title's events, once its picture is there.
    ctx->r15 = number == 3 ? 0x900 : 0x4000, ctx->rbx = number == 5 ? 0x900 : 0;
    files = 0, p3d_hook_protagonists(ctx);
    assert(!requested);
    files = 1, p3d_hook_protagonists(ctx);
    assert(requested == 2);
    ctx->r15 = 0x4000;
    for (int i = 0; i < 3; i++) {
        const int other = i == 1;
        MEM_U32(0x4008) = 0x30000u | ((i ? 8 - number : number) == 3 ? 107 : 207); // part 3 of the event
        p3d_hook_event_script(ctx);
        assert(event_title == g_event_title && event_title);
        loaded = i != 2;
        ctx->rax = 0xb00;
        p3d_hook_protagonist(ctx);
        assert(ctx->rax == (other ? 0xa00 : 0xb00));
        ctx->rsi = 20, ctx->xmm[0].f32[0] = 100, ctx->xmm[1].f32[0] = 200;
        p3d_hook_protagonist_eyes(ctx);
        assert((int)ctx->rsi == 20 + (other ? game()->eyes_part : 0));
        assert(ctx->xmm[0].f32[0] == 100 + (other ? game()->eyes_x : 0));
        assert(ctx->xmm[1].f32[0] == 200 + (other ? game()->eyes_y : 0));
        ctx->rsi = 20, p3d_hook_protagonist_light(ctx);
        assert((int)ctx->rsi == 20 + (other ? game()->light_part : 0));
    }
    free(ctx->mem_base);
}

int main(void) {
    check_game("CUSA12636", 3);
    check_game("CUSA12380", 5);
    puts("menu music, sounds and protagonists: ok");
    return 0;
}
