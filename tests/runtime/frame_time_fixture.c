// Check of the song clocks above 60 Hz (libSceVideoOut/ps4_frame_time.c, the real file).
// Build and run: tests/runtime/frame_time_test.py
#include "ps4_frame_time.h"
#include "ps4_game.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void p3d_progress_frame(GuestContext *ctx) { (void)ctx; }

enum { TIMING = 0x100, CLOCK = 0x200, MEMORY = 0x1000 };
static const Ps4Game g_game = {.title_id = "TEST", .timing_global = TIMING};
const Ps4Game *ps4_game = &g_game;

static uint8_t g_memory[MEMORY];
static GuestContext g_ctx;
static uint32_t g_hz = 120;
static int g_failures;
#define EXPECT(cond, ...) do { if (!(cond)) { printf("FAIL %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); g_failures++; } } while (0)

uint32_t ps4gpu_present_hz(void) { return g_hz; }
static int g_song_frames;
void ps4gpu_high_rate_frame(void) { g_song_frames++; }

static void put(uint64_t at, float value) { memcpy(g_memory + at, &value, 4); }
static float get(uint64_t at) { float value; memcpy(&value, g_memory + at, 4); return value; }

// The game's own: the next whole 60 Hz step.
void orig_p3d_dance_clock(GuestContext *ctx) {
    const int32_t step = (int32_t)(get(ctx->rdi) * 60) + 1;
    ctx->xmm[0].f32[0] = step / 60.0f;
    put(ctx->rdi, step / 60.0f);
    memcpy(g_memory + ctx->rdi + 8, &step, 4);
}

// One frame of dt seconds with the audio at `audio`; returns the dancers' time.
static float frame(float audio, float dt) {
    static uint32_t count;
    count++;
    put(TIMING + 8, dt);
    memcpy(g_memory + TIMING + 0xc, &count, 4);
    put(CLOCK, audio);
    g_ctx.rdi = CLOCK;
    p3d_dance_clock(&g_ctx);
    return g_ctx.xmm[0].f32[0];
}

static float scene(uint32_t offset, float second, float *end) {
    put(CLOCK + 4, second);
    g_ctx.r14 = CLOCK;
    g_ctx.rax = offset;
    g_ctx.xmm[0].f32[0] = -1;
    p3d_hook_scene_clock(&g_ctx);
    const float steps = g_ctx.xmm[0].f32[0];
    g_ctx.xmm[0].f32[0] = -1;
    p3d_hook_scene_clock_end(&g_ctx);
    *end = g_ctx.xmm[0].f32[0];
    return steps;
}

static float key_blend(float since, float span) {
    g_ctx.xmm[0].f32[0] = since;
    g_ctx.xmm[1].f32[0] = span;
    p3d_hook_key_cut(&g_ctx);
    return g_ctx.xmm[0].f32[0];
}

static void notes(float audio) {
    g_ctx.xmm[0].f32[0] = audio;
    p3d_hook_note_clock(&g_ctx);
}

int main(void) {
    float end;
    g_ctx.mem_base = g_memory;
    g_ctx.mem_size = MEMORY;

    // 60 Hz: everything stays the game's.
    g_hz = 60;
    EXPECT(frame(1.001f, 1 / 60.0f) == 61 / 60.0f, "60 Hz: the game's time changed");
    EXPECT(scene(3, 0, &end) == -1 && end == -1, "60 Hz: the scene's steps changed");
    EXPECT(key_blend(0.004f, 1 / 60.0f) == 0.004f, "60 Hz: a key changed");

    // The frame-rate cap applies while the notes move, and not in a pause.
    for (int i = 1; i <= 10; i++) notes(i / 60.0f);
    EXPECT(g_song_frames == 10, "%d of 10 frames of a song", g_song_frames);
    for (int i = 0; i < 10; i++) notes(10 / 60.0f);
    EXPECT(g_song_frames == 10, "a pause counts as a song");

    // 120 Hz: even steps from an uneven audio position and a jittering dt.
    g_hz = 120;
    double audio = 2;
    float before = frame((float)audio, 1 / 120.0f);
    for (int i = 0; i < 1200; i++) {
        audio += 1 / 120.0;
        const float jitter = (float)((i * 7 % 11 - 5) * 0.0004);
        const float now = frame((float)audio + jitter, 1 / 120.0f + jitter);
        EXPECT(fabsf(now - before - 1 / 120.0f) < 0.25f / 120, "frame %d advanced %f", i, now - before);
        EXPECT(fabs(now - audio - 1 / 120.0) < 0.004, "frame %d is %f from the audio", i, now - audio);
        EXPECT(get(CLOCK) == now, "frame %d: the clock's field differs", i);
        before = now;
    }
    // A frame shown two ticks late moves two ticks.
    audio += 2 / 120.0;
    float now = frame((float)audio, 2 / 120.0f);
    EXPECT(fabsf(now - before - 2 / 120.0f) < 0.25f / 120, "a long frame advanced %f", now - before);
    // The scene's steps are not whole and keep the offsets.
    const float steps = scene(3, 0.5f, &end);
    EXPECT(fabsf(steps - (now * 60 + 3)) < 1e-3f, "scene steps %f", steps);
    EXPECT(fabsf(end - steps - 30) < 1e-3f, "second scene time %f", end);
    // Keys: a cut holds, a dance's keys blend.
    EXPECT(key_blend(0.008f, 1 / 60.0f) == 0, "a cut was blended");
    EXPECT(key_blend(0.008f, 1 / 30.0f) == 0.008f, "a dance key was held");
    // Paused: the time stops. Another song: it is taken over at once.
    for (int i = 0; i < 60; i++) now = frame((float)audio, 1 / 120.0f);
    EXPECT(frame((float)audio, 1 / 120.0f) == now, "the time moves while paused");
    EXPECT(fabsf(frame(0.5f, 1 / 120.0f) - 0.5f - 1 / 120.0f) < 1e-5f, "a jump was smoothed");

    if (g_failures) return 1;
    printf("PASS frame time fixture\n");
    return 0;
}
