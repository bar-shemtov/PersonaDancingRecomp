// SPDX-License-Identifier: GPL-2.0-only
// The second set of totals: written for the other title's songs and characters, and the game's own left alone.
#include <assert.h>
#define recomp_call_guest runtime_call_guest // the header's own needs the translated game
#include "recomp_runtime.h"
#undef recomp_call_guest
#define recomp_call_guest fixture_call_guest
static void fixture_call_guest(GuestContext *ctx, uint64_t address);
#include "p3d_records.c"
#include "ps4_game.c"

#define STORE 0x20000ull
#define TASK 0x30000ull

static int ready, clicks, own, title_now, rules_now, second_seen;
static uint32_t listed[16], known; // COLLECTION: the characters added, the only one known so far
static int asked;
static void (*in_result)(GuestContext *ctx);

int p3d_other_game_ready(void) { return ready; }
void p3d_persona4_collection(GuestContext *ctx) { (void)ctx; }
void ps4_hook_p3d_result_update(GuestContext *ctx) { (void)ctx, clicks++; }
int p3d_title_as(int title) { const int before = title_now; title_now = title; return before; }
int p3d_title_rules(int title) { const int before = rules_now; rules_now = title; return before; }

void orig_p3d_result_task(GuestContext *ctx) { second_seen = t_second; if (in_result) in_result(ctx); }
void orig_p3d_social_condition(GuestContext *ctx) { (void)ctx, second_seen = t_second, own = title_now; }
void orig_p3d_counter_get(GuestContext *ctx) { ctx->rax = MEM_U32(STORE + 4 * ctx->rdi); }
void orig_p3d_counter_set(GuestContext *ctx) { MEM_U32(STORE + 4 * ctx->rdi) = (uint32_t)ctx->rsi; }
void orig_p3d_rank_add(GuestContext *ctx) { (void)ctx, own++; }
void orig_p3d_rank_count(GuestContext *ctx) { ctx->rax = 99; }
void orig_p3d_outfit_worn(GuestContext *ctx) { (void)ctx, own++; }
void orig_p3d_outfits_worn(GuestContext *ctx) { ctx->rax = 98; }

static void fixture_call_guest(GuestContext *ctx, uint64_t address) {
    assert(!(ctx->rsp & 15));
    if (address == game()->task_data) ctx->rax = TASK;
    else if (address == game()->item_model) ctx->rax = ctx->rdi >> 4;
    else if (address == game()->item_color) ctx->rax = ctx->rdi & 15;
    else if (address == game()->collection_add) {
        assert(ctx->rdi == TASK && !ctx->rdx);
        listed[asked++] = (uint32_t)ctx->rsi;
        ctx->rax = ctx->rsi == known && ctx->rcx;
    } else if (address == game()->list_count) ctx->rax = 8 + (uint64_t)asked;
    else assert(0);
}

static uint64_t run(GuestContext *ctx, void (*fn)(GuestContext *), uint32_t rdi, uint32_t rsi) {
    ctx->rsp = 0x8008, ctx->rdi = rdi, ctx->rsi = rsi;
    fn(ctx);
    return ctx->rax;
}

static void write_records(GuestContext *ctx) {
    run(ctx, p3d_counter_set, COUNTER_COMBOS, 500);
    run(ctx, p3d_counter_set, COUNTER_PERFECTS, 40);
    run(ctx, p3d_counter_set, 0x1b, 3); // unlocked modifiers: common
    p3d_records_flag(ctx, FLAG_FIRST + 2, 1);
    run(ctx, p3d_rank_add, 4, 0), run(ctx, p3d_rank_add, 4, 0), run(ctx, p3d_rank_add, 1, 0);
    run(ctx, p3d_outfit_worn, 0x123, 0), run(ctx, p3d_outfit_worn, 0x123, 0), run(ctx, p3d_outfit_worn, 0x124, 0);
}

static void check_game(const char *title, int number) {
    static GuestContext context;
    GuestContext *ctx = &context;
    memset(ctx, 0, sizeof *ctx);
    ctx->mem_size = 0xa00000;
    ctx->mem_base = calloc(1, ctx->mem_size);
    assert(ctx->mem_base);
    ps4_game_select(title);
    const Game *g = game();
    assert(g->title == number);
    MEM_U64(g->counters) = STORE, MEM_U32(g->counters + 8) = COUNTERS;
    const uint32_t own_group = number == 3 ? 100 : 200, other_group = 300 - own_group;
    in_result = write_records;

    // Its own song, and any song without the other game's files: the game's own totals.
    for (int i = 0; i < 2; i++) {
        ready = !i;
        MEM_U32(TASK + RESULT_SONG) = (i ? other_group : own_group) + 1;
        clicks = own = 0;
        run(ctx, p3d_result_task, 0, 0);
        assert(clicks == 1 && !second_seen && own == 6 && !t_second && !rules_now);
        assert(MEM_U32(STORE + 4 * COUNTER_COMBOS) == 500 && MEM_U32(STORE + 4 * 0x1b) == 3);
        for (uint32_t n = 0x20; n < COUNTERS; n++) assert(!MEM_U32(STORE + 4 * n));
        memset(ctx->mem_base + STORE, 0, 4 * COUNTERS);
    }

    // The other title's song: the second set, but common for the unlocked modifiers.
    ready = 1, own = 0;
    run(ctx, p3d_result_task, 0, 0);
    assert(second_seen && !own && !t_second && !rules_now);
    assert(!MEM_U32(STORE + 4 * COUNTER_COMBOS) && !MEM_U32(STORE + 4 * COUNTER_PERFECTS));
    assert(MEM_U32(STORE + 4 * 0x1b) == 3 && MEM_U32(STORE + 4 * SECOND_COMBOS) == 500);
    for (uint32_t n = 0x20; n < SECOND_COMBOS; n++) assert(!MEM_U32(STORE + 4 * n));
    for (uint32_t n = SECOND_END; n < COUNTERS; n++) assert(!MEM_U32(STORE + 4 * n));

    // Read for a character of that title, and not for one of its own.
    run(ctx, p3d_social_condition, own_group + 2, 0);
    assert(!second_seen && own == number && !title_now);
    run(ctx, p3d_social_condition, other_group + 2, 0);
    assert(second_seen && own == 8 - number && !title_now && !t_second);
    assert(run(ctx, p3d_counter_get, COUNTER_PERFECTS, 0) == 0 && run(ctx, p3d_rank_count, 4, 0) == 99);
    assert(run(ctx, p3d_outfits_worn, 0, 0) == 98 && p3d_records_flag(ctx, FLAG_FIRST + 2, 0) == -1);
    t_second = 1;
    assert(run(ctx, p3d_counter_get, COUNTER_PERFECTS, 0) == 40);
    assert(run(ctx, p3d_rank_count, 4, 0) == 2 && run(ctx, p3d_rank_count, 1, 0) == 0);
    assert(run(ctx, p3d_outfits_worn, 0, 0) == 2);
    assert(p3d_records_flag(ctx, FLAG_FIRST + 2, 0) == 1 && p3d_records_flag(ctx, FLAG_FIRST, 0) == 0);
    assert(p3d_records_flag(ctx, FLAG_LAST + 1, 0) == -1 && p3d_records_flag(ctx, FLAG_FIRST - 1, 1) == -1);
    // More outfits than the list holds.
    for (uint32_t i = 0; i < 2 * OUTFITS; i++) run(ctx, p3d_outfit_worn, 0x200 + i, 0);
    assert(run(ctx, p3d_outfits_worn, 0, 0) == OUTFITS && !MEM_U32(STORE + 4 * SECOND_END));
    t_second = 0;

    // New events: the list of one title, then the other's, then the end.
    const uint64_t first = g->characters[number == 5], then = g->characters[number == 3];
    MEM_U32(first) = own_group, MEM_U32(first + 4) = own_group + 2;
    MEM_U32(then) = other_group;
    for (int i = 0; i < 4; i++) {
        const uint32_t expected[] = {own_group, own_group + 2, other_group, 0};
        ctx->rcx = first, ctx->rdx = (uint64_t)i;
        p3d_hook_new_events(ctx);
        assert(MEM_U32(ctx->rcx + 4 * ctx->rdx) == expected[i]);
    }
    ready = 0, ctx->rcx = first, ctx->rdx = 2;
    p3d_hook_new_events(ctx);
    assert(ctx->rcx == first && ctx->rdx == 2);

    // COLLECTION: the other title's eight after its own; the first known one is selected when none is yet.
    ctx->rsp = 0x8000, ctx->r14 = TASK + 0x100, MEM_U64(TASK + 0x100) = TASK;
    ctx->r15 = UINT32_MAX, asked = 0, known = other_group + 3;
    p3d_hook_collection_characters(ctx);
    assert(!asked); // needs the other game's files
    ready = 1, p3d_hook_collection_characters(ctx);
    assert(asked == 8 && listed[0] == other_group + 1 && listed[7] == other_group + 8);
    assert(ctx->r15 == 10 && ctx->rsp == 0x8000);
    ctx->r15 = 4, asked = 0, p3d_hook_collection_characters(ctx);
    assert(asked == 8 && ctx->r15 == 4);
    free(ctx->mem_base);
}

int main(void) {
    check_game("CUSA12636", 3);
    check_game("CUSA12380", 5);
    puts("records of both titles: ok");
    return 0;
}
