// SPDX-License-Identifier: GPL-2.0-only
// Whose menus are shown: the answers per caller, the replaced functions and the main menu's dancers.
#include <assert.h>
#define recomp_call_guest runtime_call_guest // the header's own needs the translated game
#include "recomp_runtime.h"
#undef recomp_call_guest
#define recomp_call_guest fixture_call_guest
static void fixture_call_guest(GuestContext *ctx, uint64_t address);
#include "p3d_title.c"
#include "ps4_game.c"

static Ps4Config config;
static int own, ready, twins;
static uint64_t called[8];
static int calls, closed;
static uint64_t started_with[2], legend_name;
static int waits; // the main menu changes its style first
int p3d_style_menu_return(GuestContext *ctx) { (void)ctx; return waits; }
static void choose(int look) { config.effective.menu_look = look, p3d_title_set_menu_look(0); }

Ps4Config *ps4_config_get(void) { return &config; }
// The other executable's functions, copied to this address.
#define COPIED 0x1500000ull
int p3d_graft_title(uint64_t address) { return address >= COPIED ? 8 - (strcmp(ps4_game->title_id, "CUSA12636") ? 5 : 3) : 0; }
static int song, graft; // the title of the starting song
int p3d_graft_ready(void) { return graft; }
int p3d_other_game_ready(void) { return ready; }
static uint32_t added; // a song of the other game
int p3d_other_game_song(uint32_t song) { return song == added; }
void orig_p3d_main_menu_open(GuestContext *ctx) { (void)ctx, own++; }
void orig_p3d_main_menu_task(GuestContext *ctx) { (void)ctx, own++; }
void orig_p3d_main_menu_create(GuestContext *ctx) { (void)ctx, own++; }
void orig_p3d_help_window_create(GuestContext *ctx) { (void)ctx, own++; }
void orig_p3d_results_close(GuestContext *ctx) { (void)ctx, assert(p3d_title_look() == song); }
void orig_p3d_pause_menu_close(GuestContext *ctx) { (void)ctx, assert(p3d_title_look() == song); }

static uint64_t ask(GuestContext *ctx, uint64_t from) {
    const uint64_t rsp = ctx->rsp;
    ctx->rsp -= 8;
    MEM_U64(ctx->rsp) = from;
    p3d_title(ctx);
    assert(ctx->rsp == rsp);
    return ctx->rax;
}

// The game's own answer to "who is next": a friend from the cast it is told about.
void orig_p3d_menu_next_dancer(GuestContext *ctx) {
    const uint32_t from = (uint32_t)ctx->rdi, first = ask(ctx, 0x140d7e) ? 200 : 100;
    assert(ctx->rsi == 2 && (!from || from - first < 100));
    ctx->rax = twins ? first == 200 ? 210 : 111 : first + (from ? from - first : 0) % 8 + 1;
}

static void fixture_call_guest(GuestContext *ctx, uint64_t address) {
    assert(!(ctx->rsp & 15) && calls < 8);
    called[calls++] = address;
    for (int i = 0; i < 2; i++)
        if (address == game()->background_start[i]) started_with[i] = ctx->rdi;
    // A task, and its data; the chosen menus' background may be closed.
    ctx->rax = address == game()->background && closed ? 0 : 0x4000;
    if (address == game()->background_create) closed = 0;
    if (address == game()->load_sprites) legend_name = ctx->rdx;
    if (address == game()->dance_song) assert(ctx->rdi == 44), ctx->rax = song == 5 ? 218 : 101;
}

static void check_game(const char *title, int number, uint64_t menus, uint64_t select, uint64_t songs,
                       uint64_t rules) {
    static GuestContext context;
    GuestContext *ctx = &context;
    memset(ctx, 0, sizeof *ctx);
    ctx->mem_size = 0x10000;
    ctx->mem_base = calloc(1, ctx->mem_size);
    assert(ctx->mem_base);
    ps4_game_select(title);
    ctx->rsp = 0x8008;
    const uint64_t own_answer = number == 5;

    // This game's menus: its own answer everywhere, its own functions.
    choose(PS4_MENU_LOOK_AUTO);
    own = calls = 0;
    assert(p3d_title_look() == number);
    assert(ask(ctx, menus) == own_answer && ask(ctx, select) == own_answer && ask(ctx, rules) == own_answer);
    p3d_main_menu_open(ctx), p3d_main_menu_task(ctx), p3d_title_main_menu_return(ctx), p3d_help_window_create(ctx);
    p3d_hook_menu_background(ctx);
    assert(own == 4 && !calls);
    const int before = p3d_title_as(number); // copied functions are the other title's whoever asks
    assert(ask(ctx, COPIED + 0x20) == !own_answer);
    p3d_title_as(before);

    // The other game's: the menus follow it, the rules do not. Its files are needed.
    choose(number == 5 ? PS4_MENU_LOOK_P3 : PS4_MENU_LOOK_P5);
    ready = 0;
    assert(p3d_title_look() == number && ask(ctx, menus) == own_answer);
    ready = 1;
    assert(p3d_title_look() == 8 - number);
    assert(ask(ctx, menus) != own_answer && ask(ctx, select) != own_answer);
    assert(ask(ctx, songs) == own_answer && ask(ctx, rules) == own_answer);
    // SOCIAL: the look; an event's rewards and conditions go by its character, the trophies for outfits by the game.
    const uint64_t social = number == 5 ? 0x3140 : 0;
    assert(ask(ctx, 0x1162d9 + social) != own_answer && ask(ctx, 0x115c3f + social) == own_answer);
    ctx->rax = 100, assert(ask(ctx, 0x127d2b + social) == 0);
    ctx->rax = 200, assert(ask(ctx, 0x127f45 + social) == 1);
    // The partners' and the song list's questions go by the dancer and the song.
    const uint64_t later = number == 5 ? 0x2af0 : 0;
    ctx->r15 = 107, assert(ask(ctx, 0x1a0090 + later) == 0);
    ctx->rsi = 210, assert(ask(ctx, 0x1a0220 + later) == 1);
    added = number == 5 ? 104 : 204;
    ctx->rbx = added, assert(ask(ctx, songs) != own_answer);
    assert(ask(ctx, 0xf5865 + social) != own_answer); // COLLECTION: its results count for its own dancer
    ctx->rbx = 0, assert(ask(ctx, songs) == own_answer);
    // SOCIAL's other board: every screen follows it, but the main menu stays.
    own = calls = 0, p3d_title_set_look(number);
    assert(p3d_title_look() == number && p3d_title_menu_look() == 8 - number && ask(ctx, menus) == own_answer);
    p3d_help_window_create(ctx);
    assert(own == 1 && !calls);
    p3d_title_main_menu_return(ctx);
    assert(own == 1 && calls == 1 && called[0] == game()->menu_return);
    p3d_title_set_look(0), own = 4, calls = 0, ctx->rsp = 0x8008;
    assert(p3d_title_look() == 8 - number);
    // The pause menu of a song has the song's look until it has closed; another one the menus'.
    const uint64_t returns = number == 5 ? 0x5fdd6 : 0x5cc96;
    song = number, graft = 1, ctx->rsp = 0x8008;
    MEM_U64(ctx->rsp) = 0x1234, p3d_title_pause_open(ctx);
    assert(p3d_title_look() == 8 - number);
    MEM_U64(ctx->rsp) = returns, graft = 0, p3d_title_pause_open(ctx); // a build of one game
    assert(p3d_title_look() == 8 - number && !calls);
    graft = 1, ctx->r14 = 44, ctx->rdi = 1, ctx->rsi = 2, ctx->rdx = 3;
    p3d_title_pause_open(ctx);
    assert(calls == 2 && called[0] == game()->dance_song && called[1] == game()->legend_place && ctx->rsp == 0x8008);
    assert(ctx->rdi == 1 && ctx->rsi == 2 && ctx->rdx == 3);
    assert(p3d_title_look() == number && ask(ctx, menus) == own_answer && p3d_title_menu_look() == 8 - number);
    // The results, with a pause menu of their own, keep it until both have closed.
    MEM_U64(ctx->rsp) = number == 5 ? 0x74c8f : 0x71b4f, p3d_title_pause_open(ctx);
    assert(ask(ctx, 0x71bd0 + social) == own_answer && ask(ctx, 0x732f5 + social) != own_answer);
    MEM_U64(0x4078) = 9, p3d_pause_menu_close(ctx); // the results' own
    MEM_U64(0x4078) = 3, p3d_pause_menu_close(ctx); // the song's
    assert(p3d_title_look() == number && calls == 4);
    p3d_results_close(ctx), song = 0;
    assert(calls == 5 && called[4] == game()->legend_place && ctx->rsp == 0x8008);
    // The button legend gets the pictures of the other look first, then its own as the game asks for them.
    calls = 0, ctx->rsp = 0x8000, ctx->rdi = 0x5000, ctx->rsi = 0xf5, ctx->rdx = 0x100000, ctx->rcx = 0x200000;
    p3d_title_legend_load(ctx);
    assert(calls == 1 && called[0] == game()->load_sprites && ctx->rdx == 0x100000 && ctx->rcx == 0x200000);
    assert(legend_name == 0x100000 + (number == 3 ? -0xbell : 0xbell) && ctx->rdi == 0x5000 && ctx->rsi == 0xf5);
    calls = 0, ctx->rsp = 0x8008;
    assert(p3d_title_look() == 8 - number);
    // Everything about one title, and only its rules.
    assert(!p3d_title_as(8 - number));
    assert(ask(ctx, rules) != own_answer && ask(ctx, 0x1234) != own_answer);
    assert(p3d_title_as(0) == 8 - number);
    const uint64_t last_song = 0x73b50 + social; // result.c: a rule inside the look
    assert(ask(ctx, last_song) == own_answer && !p3d_title_rules(8 - number));
    assert(ask(ctx, last_song) != own_answer && ask(ctx, 0x1234) == own_answer);
    assert(p3d_title_rules(0) == 8 - number);
    MEM_U64(ctx->rsp) = 0x1234;
    ctx->rdi = 7;
    MEM_U32(0x4000) = 10; // the title's background is drawn
    p3d_main_menu_open(ctx);
    const int starts = 2;
    assert(own == 4 && calls == 4 + starts && called[0] == game()->own_background);
    // P3D's stays, idle, for the next title screen; P5D's is closed.
    assert(called[1] == (number == 3 ? 0x1f2b20 : 0x154d80) && MEM_U32(0x4000) == (number == 3 ? 2 : 10));
    assert(called[2] == game()->background && called[3] == game()->background_start[0]);
    assert(called[3 + starts] == game()->menu_open && ctx->rdi == 7 && ctx->rsp == 0x8010);
    assert(started_with[0] == 0x4000 && started_with[1] == (number == 3 ? 1 : 0x4000));
    calls = 0, closed = 1, ctx->rsp = 0x8008;
    p3d_main_menu_open(ctx); // made again; Persona 3's is not started before it has loaded
    assert(!closed && called[3] == game()->background_create && calls == (number == 3 ? 8 : 5));
    calls = 0, ctx->rsp = 0x8000;
    p3d_hook_menu_background(ctx);
    assert(calls == 1 && called[0] == game()->background_create && ctx->rsp == 0x8000);

    // Dancers: the casts take turns with the other game's files; the twins only in Persona 5's menu.
    ctx->rsp = 0x8008, ctx->rdi = 103, ctx->rsi = 2, ready = 0;
    choose(PS4_MENU_LOOK_P3);
    // Without them the game picks from its own cast.
    const uint64_t third = number == 3 ? 103 : 203;
    ctx->rdi = third, p3d_menu_next_dancer(ctx);
    assert(ctx->rax == third + 1);
    ready = 1;
    ctx->rdi = 103, ctx->rsi = 2, p3d_menu_next_dancer(ctx);
    assert(ctx->rax == 204);
    ctx->rdi = 204, ctx->rsi = 2, p3d_menu_next_dancer(ctx);
    assert(ctx->rax == 105);
    twins = 1;
    ctx->rdi = 105, ctx->rsi = 2, p3d_menu_next_dancer(ctx);
    assert(ctx->rax == PROTAGONIST_P5);
    ctx->rdi = 204, ctx->rsi = 2, p3d_menu_next_dancer(ctx);
    assert(ctx->rax == 111);
    choose(PS4_MENU_LOOK_P5);
    ctx->rdi = 105, ctx->rsi = 2, p3d_menu_next_dancer(ctx);
    assert(ctx->rax == TWINS && !t_title);
    ctx->rdi = 204, ctx->rsi = 2, p3d_menu_next_dancer(ctx);
    assert(ctx->rax == 111);
    twins = 0;

    // Another choice in the settings changes nothing until the main menu takes it over.
    p3d_title_set_look(8 - number), p3d_title_set_menu_look(3);
    assert(p3d_title_chosen_look() == 5 && p3d_title_menu_look() == 3 && p3d_title_look() == 3);
    p3d_title_set_menu_look(5);
    assert(p3d_title_menu_look() == 5 && p3d_title_look() == 5);
    own = calls = 0, waits = 1, p3d_title_main_menu_return(ctx), waits = 0;
    assert(!own && !calls);
    ready = 0;
    assert(p3d_title_chosen_look() == number && p3d_title_menu_look() == number);
    free(ctx->mem_base);
}

int main(void) {
    // A main menu caller, two in the song list (its look, its songs), one in datItem.c.
    check_game("CUSA12636", 3, 0x141b04, 0x1aafe0, 0x1c345a, 0xc7770);
    check_game("CUSA12380", 5, 0x144dc4, 0x1adad0, 0x1c5f4a, 0xca8b0);
    puts("P3D title checks passed");
    return 0;
}
