// SPDX-License-Identifier: GPL-2.0-only
// The game's side of CROSS-SAVE (games/p3d/p3d_cross_save.c) with a made-up server: what is sent and taken, and the task's steps.
#undef NDEBUG
#include <assert.h>
#define recomp_call_guest runtime_call_guest // the header's own needs the translated game
#include "recomp_context.h"
#undef recomp_call_guest
#define recomp_call_guest fixture_call_guest
void fixture_call_guest(GuestContext *c, uint64_t function);
#include "p3d_cross_save.c"
#include "ps4_rtc.h"

enum { MEMORY = 0x400000, TASK = 0x1000, TRANSFER = 0x1048, BUFFER = 0x10000, TAKEN = 0x200000, IMAGE_SIZE = 0xf5000 };
static GuestContext ctx;
static uint8_t image[IMAGE_SIZE];

// Stand-ins.
static Ps4Game game = {.title_id = "CUSA12636"};
const Ps4Game *ps4_game = &game;
static uint8_t server[2 * IMAGE_SIZE], own[64], got[64];
static size_t server_size, own_size, got_size;
static int linked = 1, starts = 1, backups, backup_fails;
static Ps4CrossSaveState state;
static uint64_t spinner;
void recomp_call_guest(GuestContext *c, uint64_t function) {
    assert(c->rsp % 16 == 0);
    if (function == 0x140210) c->rax = spinner;
    else if (function == 0x13ff60) { assert(c->rdi == 2 && !spinner); spinner = 0x77; }
    else { assert(function == 0x1401f0 && c->rdi == 0x77 && spinner); spinner = 0; }
}
int ps4_cross_save_linked(void) { return linked; }
int ps4_cross_save_fetch(const char *title) { assert(!strcmp(title, "CUSA12636")); return state = PS4_CROSS_SAVE_WORKING, starts ? 0 : -1; }
int ps4_cross_save_send(const char *title, const void *data, size_t size) {
    assert(!strcmp(title, "CUSA12636") && size <= sizeof server);
    memcpy(server, data, size), server_size = size;
    return state = PS4_CROSS_SAVE_WORKING, starts ? 0 : -1;
}
Ps4CrossSaveState ps4_cross_save_state(void) { return state; }
uint8_t *ps4_cross_save_take(size_t *size) {
    uint8_t *copy = malloc(server_size);
    return memcpy(copy, server, *size = server_size);
}
int ps4_savedata_backup(const char *name, int keep) { assert(!strcmp(name, "SYSTEM") && keep == 5); return backups++, backup_fails ? -1 : 0; }
uint8_t *p3d_persona4_give_save(size_t *size) {
    if (!own_size) return NULL;
    uint8_t *copy = malloc(own_size);
    return memcpy(copy, own, *size = own_size);
}
int p3d_persona4_take_save(const uint8_t *data, size_t size) { assert(size <= sizeof got); memcpy(got, data, size); return got_size = size, 0; }

static uint8_t *at(uint64_t address) { return ctx.mem_base + address; }
static uint32_t *word(uint64_t address) { return (uint32_t *)at(address); }

static uint64_t once(void) {
    ctx.rdi = TRANSFER, ctx.rsp = 0x3008;
    p3d_cross_save_transfer(&ctx);
    assert(ctx.rsp == 0x3010);
    return ctx.rax;
}
static uint64_t transfer(int fetches, Ps4CrossSaveState ends) {
    *word(TRANSFER) = 0, *word(TRANSFER + 4) = (uint32_t)fetches, *(uint64_t *)at(TRANSFER + 0x10) = BUFFER;
    *word(TRANSFER + 0x28) = 2, *word(TRANSFER + 0x2c) = 0x7a800;
    uint64_t result = once();
    if (!starts) return result;
    assert(!result && spinner && !once());
    state = ends, result = once();
    assert(!spinner);
    return result;
}
static uint32_t step(uint32_t now) {
    ctx.r15 = TASK, *word(TASK + 4) = now;
    p3d_cross_save_step(&ctx);
    return *word(TASK + 4);
}

int main(void) {
    ctx.mem_base = calloc(1, MEMORY), ctx.mem_size = MEMORY;
    for (size_t i = 0; i < sizeof image; i++) image[i] = (uint8_t)(i * 7 + i / 251);
    memset(own, 4, own_size = 40);

    // Sent whole with Persona 4's part, and the same comes back.
    memcpy(at(BUFFER), image, sizeof image);
    assert(transfer(0, PS4_CROSS_SAVE_DONE) == 1 && server_size == 16 + sizeof image + 40 && !memcmp(server + 16 + sizeof image, own, 40));
    memset(at(BUFFER), 0, sizeof image);
    assert(transfer(1, PS4_CROSS_SAVE_DONE) == 1 && !memcmp(at(BUFFER), image, sizeof image));

    // The other save replaces this one once this one is copied.
    assert(step(0x8) == 0x8 && step(0x20) == 0x20 && !backups && !got_size);
    assert(step(0x21) == 0x21 && backups == 1 && got_size == 40 && !memcmp(got, own, 40));
    backup_fails = 1, got_size = 0;
    assert(step(0x21) == 0xe && !got_size);
    // It is written with a head of 8 bytes in its second half.
    *(uint64_t *)at(TASK + 0x40) = BUFFER, ctx.rdi = TAKEN;
    p3d_cross_save_image(&ctx);
    assert(!memcmp(at(TAKEN), image + 0x20, 0x7a7e0) && !memcmp(at(TAKEN + 0x7a7e0), image + 0x7a808, 0xd6e68 - 0x7a7e0));
    assert(!*at(TAKEN + 0xd6e68));

    // A device without Persona 4 passes its part on. One that found nothing on the server has none.
    own_size = 0;
    assert(transfer(0, PS4_CROSS_SAVE_DONE) == 1 && server_size == 16 + sizeof image + 40 && !memcmp(server + 16 + sizeof image, own, 40));
    assert(transfer(1, PS4_CROSS_SAVE_NONE) == 2);
    assert(transfer(0, PS4_CROSS_SAVE_DONE) == 1 && server_size == 16 + sizeof image);

    // What fails, and what is not ours.
    assert(transfer(0, PS4_CROSS_SAVE_FAILED) == 2 && transfer(1, PS4_CROSS_SAVE_FAILED) == 3);
    starts = 0;
    assert(transfer(0, 0) == 2 && !spinner && transfer(1, 0) == 3 && !spinner);
    starts = 1, server_size--;
    assert(transfer(1, PS4_CROSS_SAVE_DONE) == 3);
    server_size++, server[0] = 'X';
    assert(transfer(1, PS4_CROSS_SAVE_DONE) == 3);
    server_size = 3;
    assert(transfer(1, PS4_CROSS_SAVE_DONE) == 3);

    // Without a link the task ends. Nobody is asked to sign in.
    linked = 0;
    assert(step(0x8) == 0x13 && step(0x5) == 0x5);
    ctx.rax = ctx.rbx = 0, ctx.r14 = 1;
    p3d_cross_save_sign_in(&ctx);
    assert((ctx.rax & 1) && (ctx.rbx ^ ctx.r14) & 1);

    // The date of a save of a console, which counts from the year 1.
    OrbisRtcTick utc = {63771711696000000ULL}, local;
    assert(!sceRtcConvertUtcToLocalTime(&utc, &local) && local.tick == 1636114896000000ULL);
    assert(!sceRtcConvertUtcToLocalTime(&local, &utc) && utc.tick == local.tick);
    free(ctx.mem_base), keep_persona4(NULL, 0);
    puts("cross-save in the game: sending, taking, the copy before it, errors and dates passed");
}
