// Check of 30 pictures per second in the whole game (games/p3d/p3d_half_rate.c, the real file), with a made-up task.
// Build and run: tests/runtime/p3d_half_rate_test.py
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "ps4_config.h"
#include "ps4_game.h"
#define recomp_call_guest runtime_call_guest // the header's own needs the translated game
#include "recomp_runtime.h"
#undef recomp_call_guest
#define recomp_call_guest fixture_call_guest
void fixture_call_guest(GuestContext *ctx, uint64_t function);
#include "p3d_half_rate.c"

enum { ENGINE = 0x100, MODELS = ENGINE + 0x2108, OLD_MODEL = 0x3000, NEW_MODEL = 0x3100, STACK = 0x7ff8, MEMORY = 0x8000 };
static const Ps4Game g_game = {.title_id = "CUSA12636", .timing_global = ENGINE};
const Ps4Game *ps4_game = &g_game;
static Ps4Config g_config;
Ps4Config *ps4_config_get(void) { return &g_config; }

static uint8_t g_memory[MEMORY];
static GuestContext g_ctx;
static char g_log[256];
static float g_total;
static int g_failures;
#define EXPECT(cond) do { if (!(cond)) { printf("FAIL %d: %s (%s)\n", __LINE__, #cond, g_log); g_failures++; } } while (0)

static void note(const char *text) { strncat(g_log, text, sizeof g_log - strlen(g_log) - 1); }
static uint64_t get64(uint64_t at) { uint64_t v; memcpy(&v, g_memory + at, 8); return v; }
static void put64(uint64_t at, uint64_t v) { memcpy(g_memory + at, &v, 8); }
static float getf(uint64_t at) { float v; memcpy(&v, g_memory + at, 4); return v; }
static void putf(uint64_t at, float v) { memcpy(g_memory + at, &v, 4); }

void orig_p3d_queue_draw(GuestContext *ctx) { note("d"), ctx->rsp += 8; }
void orig_p3d_queue_target_draw(GuestContext *ctx) { note("t"), ctx->rsp += 8; }
void orig_p3d_queue_screen_draw(GuestContext *ctx) { note("s"), ctx->rsp += 8; }

static void task_calls(void (*function)(GuestContext *)) {
    const uint64_t rsp = g_ctx.rsp;
    g_ctx.rsp -= 8;
    function(&g_ctx);
    EXPECT(g_ctx.rsp == rsp);
}

// The task: takes its time, draws, and puts a model before the others of the first list.
void orig_p3d_update(GuestContext *ctx) {
    uint32_t frame;
    memcpy(&frame, g_memory + ENGINE + 0xc, 4);
    char text[32];
    snprintf(text, sizeof text, "[%u ", frame);
    note(text);
    g_total += getf(ENGINE + 8);
    EXPECT(fabsf(getf(ENGINE + 4) - g_total) < 1e-5f);
    task_calls(p3d_queue_draw), task_calls(p3d_queue_target_draw), task_calls(p3d_queue_screen_draw);
    ctx->rax = 0x1234;
    p3d_hook_queue_model(ctx);
    note(ctx->rax ? "k" : "");
    put64(OLD_MODEL + 0x38, NEW_MODEL);
    put64(MODELS, NEW_MODEL);
    note("]");
    put64(ctx->rsp, 0); // the return address is not the task's
    ctx->rsp += 8;
}

void fixture_call_guest(GuestContext *ctx, uint64_t function) {
    EXPECT((function == 0x281ea0 || function == 0x1d42b0) && ctx->rsp % 16 == 0);
    note(function == 0x1d42b0 ? "g" : ctx->rdi == 1 ? "1" : ctx->rdi == 2 ? "2" : "?");
}

static void picture(float seconds) {
    putf(ENGINE + 8, seconds);
    putf(ENGINE + 4, getf(ENGINE + 4) + seconds);
    put64(MODELS, OLD_MODEL);
    put64(OLD_MODEL + 0x38, 0);
    g_log[0] = 0;
    g_ctx.rsp = STACK - 0x100;
    put64(g_ctx.rsp, 0x295f1b);
    p3d_update(&g_ctx);
    EXPECT(g_ctx.rsp == STACK - 0x100 + 8);
}

int main(void) {
    g_ctx.mem_base = g_memory;
    g_ctx.mem_size = MEMORY;
    g_config.effective.frame_rate_cap = 60;
    picture(1 / 60.0f);
    EXPECT(!strcmp(g_log, "[0 dtsk]"));
    // Two runs with half the time: the first draws nothing, keeps no model, and its threads are waited for.
    g_config.effective.frame_rate_cap = 30;
    picture(1 / 30.0f);
    EXPECT(!strcmp(g_log, "[0 ]g12[1 dtsk]"));
    EXPECT(get64(MODELS) == NEW_MODEL && get64(OLD_MODEL + 0x38) == NEW_MODEL);
    EXPECT(fabsf(g_total - 3 / 60.0f) < 1e-5f && fabsf(getf(ENGINE + 4) - g_total) < 1e-5f);
    if (g_failures) return 1;
    printf("PASS half rate fixture\n");
    return 0;
}
