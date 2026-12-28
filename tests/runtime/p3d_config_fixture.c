// SPDX-License-Identifier: GPL-2.0-only
// Synthetic CONFIG frame. Exercise the real callbacks with guest offsets and a recording host.
#include <assert.h>
#include "p3d_config_menu.c"
#include "ps4_game.c"

static int look = 3;
int p3d_title_look(void) { return look; }

static Ps4Config config;
static Ps4GpuMenuSettings host;
static int page = -1, saved, forwarded;
Ps4Config *ps4_config_get(void) { return &config; }
void ps4_config_lock(void) {}
void ps4_config_unlock(void) {}
void ps4_config_defaults(Ps4Settings *s) { memset(s, 0, sizeof(*s)); }
int ps4_config_save(Ps4Config *cfg) { assert(cfg == &config); saved++; return 0; }
int ps4gpu_menu_settings(Ps4GpuMenuSettings *out) { *out = host; return 0; }
void ps4gpu_menu_update_settings(const Ps4GpuMenuSettings *s) { host = *s; }
void ps4gpu_set_perf_overlay(int enabled) { host.show_fps_counter = enabled; }
void ps4_settings_menu_open_page(int p) { page = p; }
uint64_t recomp_vm_alloc_named(GuestContext *ctx, size_t size, int prot, int flags, const char *name) {
    assert(size == 4096 && prot == (PROT_READ | PROT_WRITE));
    return 0x10000;
}
void orig_p3d_config_menu_create(GuestContext *ctx) { forwarded++; }
static int title_flag = -1; // the answer for a flag kept for each title
int p3d_records_flag(GuestContext *ctx, uint32_t flag, int set) { (void)ctx, (void)flag, (void)set; return title_flag; }
int p3d_persona4_save_flag(uint32_t flag, int set) { (void)flag, (void)set; return -1; }
void orig_p3d_flag_get(GuestContext *ctx) { forwarded++; }
void orig_p3d_flag_set(GuestContext *ctx) { forwarded++; }
void orig_p3d_flag_clear(GuestContext *ctx) { forwarded++; }
void orig_p3d_config_default(GuestContext *ctx) { forwarded++; }

int main(void) {
    // Per-game addresses (core/ps4_game.h): P5D call sites map to the P3D ones the tables are written with.
    ps4_game_select("CUSA12380");
    assert(ps4_game->flag_count == 0x7eed58 && ps4_game_call_site(0x1399ca) == 0x13688a);
    assert(ps4_game_call_site(0x13688a) == 0);
    ps4_game_select(NULL);
    assert(ps4_game->flag_count == 0x7eacd8 && ps4_game_call_site(0x13688a) == 0x13688a);
    static GuestContext context;
    GuestContext *ctx = &context;
    ctx->mem_size = 0x800000;
    ctx->mem_base = calloc(1, ctx->mem_size);
    assert(ctx->mem_base);
    p3d_config_menu_create(ctx);
    assert(forwarded == 1);
    ctx->rdi = MENU_OBJECT_SIZE;
    p3d_config_menu_size(ctx);
    uint64_t size = ctx->rdi;
    p3d_config_menu_loop(ctx);
    ctx->rcx = 0x20000;
    ctx->rax = ctx->r15 * 3;
    MEM_U32(ctx->rcx) = 7;
    p3d_config_menu_row(ctx);
    assert(ctx->rax == 0 && MEM_U32(ctx->rcx) == 7);
    P3dConfigRow *table = (P3dConfigRow *)(ctx->mem_base + ctx->rcx);
    ctx->r14 = ctx->rcx;
    ctx->rax = 1;
    ctx->rsi = 2;
    ctx->rdx = 11;
    p3d_config_legend(ctx);
    p3d_config_confirm(ctx);
    assert(page == -1 && ctx->rsi == 2 && ctx->rdx == 11);
    int actions = 0;
    const int want[] = {PS4GPU_MENU_PAGE_GAMES, PS4GPU_MENU_PAGE_DISPLAY, PS4GPU_MENU_PAGE_SYSTEM, PS4GPU_MENU_PAGE_PROGRESS, PS4GPU_MENU_PAGE_DLC,
                        PS4GPU_MENU_PAGE_CONTROLS};
    P3dConfigRow *skip = NULL, *menus = NULL;
    for (int i = P3D_CONFIG_ROWS; i < TOTAL_ROWS; i++) {
        const P3dConfigRow *r = &table[i];
        assert(STATE_BASE + (r->id + 1) * STATE_SIZE <= size);
        if (r->kind == P3D_ROW_FLAG && !strcmp((char *)ctx->mem_base + r->label, "Skip intro")) skip = table + i;
        if (r->kind == P3D_ROW_FLAG && !strcmp((char *)ctx->mem_base + r->label, "Persona 5 menus")) menus = table + i;
        if (r->kind != P3D_ROW_ACTION) continue;
        assert(!r->variable && actions < 6);
        ctx->r14 = g_page + i * sizeof(*r);
        ctx->rax = r->id - 3;
        p3d_config_switch_input(ctx);
        assert(ctx->rax == 7 - 3);
        p3d_config_legend(ctx);
        assert(ctx->rsi == 9 && ctx->rdx == 2);
        page = -1;
        ctx->rax = 0x100;
        p3d_config_confirm(ctx);
        assert(page == -1);
        ctx->rax = 1;
        p3d_config_confirm(ctx);
        assert(page == want[actions++]);
    }
    assert(actions == 6 && skip && menus);
    ctx->rdi = 1;
    p3d_flag_get(ctx);
    assert(forwarded == 2);
    title_flag = 1; // kept for each title: answered there, but clearing is the game's
    const uint64_t stack = ctx->rsp;
    p3d_flag_get(ctx);
    assert(ctx->rax == 1 && forwarded == 2);
    ctx->rsp = stack, ctx->rdi = 1, p3d_flag_set(ctx);
    assert(forwarded == 2);
    ctx->rsp = stack, ctx->rdi = 1, p3d_flag_clear(ctx);
    assert(forwarded == 3);
    ctx->rsp = stack, title_flag = -1;
    ctx->rdi = skip->variable;
    p3d_flag_get(ctx);
    assert(!ctx->rax && ctx->rsp == 8);
    ctx->rbp = 0x30000;
    ctx->r12 = 0x40000;
    ctx->r13 = MEM_U64(ctx->rbp - 0x30) = 0x50000;
    MEM_U32(ctx->r13 + 0x58) = skip->id;
    ctx->rdi = 0xffffffff;
    p3d_config_help_color(ctx);
    assert(ctx->rdi == 0xffffff00);
    MEM_U32(ctx->r13 + 0x98) = 1;
    ctx->rdi = 0xffffffff;
    p3d_config_help_color(ctx);
    assert(ctx->rdi == 0xffffffff);
    config.effective.skip_intro = 1;
    ctx->rcx = skip->id - 6;
    p3d_config_switch_a(ctx);
    assert(MEM_U32(ctx->r12 + 0x18) == 1);
    assert(MEM_U16(ctx->r13 + STATE_BASE + skip->id * STATE_SIZE + 0x14) == 1);
    MEM_U32(ctx->r12 + 0x18) = 0; // pending edit before OK
    ctx->rcx = skip->id - 6;
    p3d_config_switch_a(ctx);
    assert(MEM_U32(ctx->r12 + 0x18) == 0 && !saved);
    ctx->rdi = skip->variable;
    p3d_flag_clear(ctx);
    p3d_flag_set(ctx);
    assert(saved == 2 && host.skip_intro && config.file.skip_intro && !config.launch.skip_intro);
    // Whose menus: the setting has three values, the row two. The running game's (P3D) is OFF, which is no change.
    ctx->rsp = stack, ctx->rdi = menus->variable, p3d_flag_clear(ctx);
    assert(saved == 2 && config.file.menu_look == PS4_MENU_LOOK_AUTO);
    ctx->rsp = stack, ctx->rdi = menus->variable, p3d_flag_set(ctx);
    assert(saved == 3 && config.file.menu_look == PS4_MENU_LOOK_P5 && host.menu_look == PS4_MENU_LOOK_P5);
    ctx->rsp = stack, ctx->rdi = menus->variable, p3d_flag_get(ctx);
    assert(ctx->rax == 1);
    ctx->rsp = stack, ctx->rdi = menus->variable, p3d_flag_clear(ctx);
    assert(saved == 4 && config.file.menu_look == PS4_MENU_LOOK_P3);
    ctx->rsp = stack, ctx->rsi = menus->variable, p3d_config_default(ctx);
    assert(ctx->rax == 0);
    ctx->rsp = stack;
    for (look = 3; look <= 5; look += 2) { // Persona 5's drawing has no picture for the port's tab
        float y = 100;
        memcpy(ctx->mem_base + ctx->rbp - 0x84, &y, sizeof y);
        ctx->rax = g_row_id[1] - 3;
        p3d_config_switch_row(ctx);
        assert(ctx->rax == (look == 5 ? 0x15 : 0x14) - 3);
        memcpy(&y, ctx->mem_base + ctx->rbp - 0x84, sizeof y);
        assert(y == (look == 5 ? 110 : 100));
    }
    free(ctx->mem_base);
    puts("CONFIG page routing, legend, help suppression, state synchronization and commit passed");
}
