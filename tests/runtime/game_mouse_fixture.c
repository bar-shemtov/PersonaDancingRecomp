// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Checks for the mouse in the game's own menus: core/ps4_game_mouse.c (window -> 960x540 layout
 * mapping with letterbox/pillarbox, PS4_MOUSE_SCRIPT parsing and replay, per-site event counting,
 * the [input] mouse switch) and modules/libScePad/ps4_p3d_menu_mouse.c (the appListState port and
 * the shared list hook, the pad virtual-button hook and the button legend hooks) on synthetic guest
 * memory: no game code or
 * data is used. The guest structures are laid out as documented in ps4_p3d_menu_mouse.h; the hooks
 * are called the way the translated code calls them (registers as at the hooked instruction).
 * Prints "PASS name" / "FAIL name: why" and "SUMMARY pass=N fail=M"; exits 1 on any failure.
 */
#include "ps4_config.h"
#include "ps4_game_mouse.h"
#include "ps4_p3d_menu_mouse.h"
#include "menu_gesture.h"
#include "ps4_view_area.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_pass = 0;
static int g_fail = 0;

static void check(const char *name, int ok, const char *why) {
    if (ok) {
        printf("PASS %s\n", name);
        g_pass++;
    } else {
        printf("FAIL %s: %s\n", name, why);
        g_fail++;
    }
}

/* --- ps4_config_get stub: [input] mouse comes from g_config --- */
static Ps4Config g_config;
Ps4Config *ps4_config_get(void) {
    return &g_config;
}

/* --- ps4_frame_rate_song_frame stub (libSceVideoOut/ps4_frame_time.c): counts song-play frames --- */
static int g_song_frames;
void ps4_frame_rate_song_frame(void) {
    g_song_frames++;
}

// Normal title input, without the development shortcut to CONFIG.
int p3d_intro_route_title(void) { return 0; }
static int g_look = 3; // "p5" as the first argument: Persona 5's menus
int p3d_title_look(void) { return g_look; }
int p3d_progress_request(int action) { (void)action; return 0; }
void p3d_persona4_screen(const char *name) { (void)name; }

/* --- the settings menu and the pause button's drawing (libSceVideoOut/ps4_settings_menu.m), recorded --- */
static int g_menu_opens;
static const char *g_menu_gesture;
void ps4_settings_menu_open_by_gesture(const char *gesture) {
    g_menu_opens++;
    g_menu_gesture = gesture;
}
static float g_menu_hold = -1.f;
void ps4_settings_menu_hold_progress(float progress) {
    g_menu_hold = progress;
}
static int g_pause_visible, g_pause_pressed;
static float g_pause_hold = -1.f;
void ps4_settings_pause_button(int visible, int pressed, float hold) {
    g_pause_visible = visible;
    g_pause_pressed = pressed;
    g_pause_hold = hold;
}
/* ps4_config_pause_button_on (core/ps4_config.c, tested by config_test.py) with the macOS rule. */
int ps4_config_pause_button_on(int pause_button) {
    return pause_button == PS4_PAUSE_BUTTON_ON;
}

/* --- controllable clock --- */
static uint64_t g_now_us = 1000000;
static uint64_t fake_clock(void) {
    return g_now_us;
}
static void advance_ms(uint64_t ms) {
    g_now_us += ms * 1000;
}

static int near(float a, float b) {
    return fabsf(a - b) < 0.01f;
}

static void map_checks(void) {
    float x, y;
    char why[128];
    int in = ps4_game_mouse_map(0.5f, 0.5f, 1280.f, 720.f, &x, &y);
    snprintf(why, sizeof(why), "in=%d (%g, %g)", in, x, y);
    check("16:9 view: centre maps to (480, 270)", in && near(x, 480.f) && near(y, 270.f), why);
    in = ps4_game_mouse_map(0.f, 0.f, 1280.f, 720.f, &x, &y);
    check("16:9 view: top-left corner is (0, 0) and inside", in && near(x, 0.f) && near(y, 0.f), why);
    in = ps4_game_mouse_map(1.f, 1.f, 1280.f, 720.f, &x, &y);
    check("16:9 view: the far edge is outside", !in, why);
    // Wide view 2000x720: image 1280x720 centred, bars of 360 on both sides.
    in = ps4_game_mouse_map(0.1f, 0.5f, 2000.f, 720.f, &x, &y);
    snprintf(why, sizeof(why), "in=%d (%g, %g)", in, x, y);
    check("pillarbox: a point in the left bar is outside", !in, why);
    in = ps4_game_mouse_map(360.f / 2000.f, 0.25f, 2000.f, 720.f, &x, &y);
    snprintf(why, sizeof(why), "in=%d (%g, %g)", in, x, y);
    check("pillarbox: the image's left edge maps to x=0", in && near(x, 0.f) && near(y, 135.f), why);
    in = ps4_game_mouse_map(1000.f / 2000.f, 0.5f, 2000.f, 720.f, &x, &y);
    check("pillarbox: centre maps to (480, 270)", in && near(x, 480.f) && near(y, 270.f), why);
    // Tall view 1280x1378 (seen in a resolution probe): image 1280x720, bars of 329 above/below.
    in = ps4_game_mouse_map(0.5f, 300.f / 1378.f, 1280.f, 1378.f, &x, &y);
    snprintf(why, sizeof(why), "in=%d (%g, %g)", in, x, y);
    check("letterbox: a point in the top bar is outside", !in, why);
    in = ps4_game_mouse_map(0.25f, (329.f + 360.f) / 1378.f, 1280.f, 1378.f, &x, &y);
    snprintf(why, sizeof(why), "in=%d (%g, %g)", in, x, y);
    check("letterbox: (0.25, middle) maps to (240, 270)", in && near(x, 240.f) && near(y, 270.f), why);
    in = ps4_game_mouse_map(-1.f, -1.f, 1280.f, 720.f, &x, &y);
    check("outside the view (-1, -1) is outside", !in, why);
    in = ps4_game_mouse_map(0.5f, 0.5f, 0.f, 0.f, &x, &y);
    check("an empty view maps nothing", !in, why);
    float nx, ny;
    int ok = 1;
    const float views[][2] = {{1280.f, 720.f}, {2000.f, 720.f}, {1280.f, 1378.f}, {3456.f, 2234.f}};
    for (int v = 0; v < 4; v++) {
        for (float lx = 0.f; lx < 960.f; lx += 119.5f) {
            for (float ly = 0.f; ly < 540.f; ly += 67.25f) {
                ps4_game_mouse_unmap(lx, ly, views[v][0], views[v][1], &nx, &ny);
                ok &= ps4_game_mouse_map(nx, ny, views[v][0], views[v][1], &x, &y) && fabsf(x - lx) < 0.05f &&
                      fabsf(y - ly) < 0.05f;
            }
        }
    }
    check("unmap/map round trip over the layout space in four view shapes", ok, "a point moved");
    const Ps4GameMouseRect rects[2] = {{10.f, 10.f, 100.f, 20.f}, {10.f, 30.f, 100.f, 20.f}};
    check("hit test: inside the first rect", ps4_game_mouse_hit(rects, 2, 50.f, 29.9f) == 0, "");
    check("hit test: shared edge belongs to the second rect", ps4_game_mouse_hit(rects, 2, 50.f, 30.f) == 1, "");
    check("hit test: right of the rects misses", ps4_game_mouse_hit(rects, 2, 110.f, 15.f) == -1, "");
}

// The image area (ps4_game_mouse_set_image_area, core/ps4_view_area.h): the mapping fits the 16:9 image into
// the area the host sets, as the presenter does. Sizes from the iPhone Duo simulator: closed, the 678x466 pt
// view's image area is 0,82 678x384 (below the camera's occlusion region), the image 678x381.4 at y 83.3.
static void image_area_checks(void) {
    float x, y, nx, ny;
    char why[160];
    check("image area: a valid area is accepted",
          ps4_game_mouse_set_image_area(0.f, 82.f / 466.f, 1.f, 384.f / 466.f) == 0, "");
    const float iy = 82.f + (384.f - 678.f * 9.f / 16.f) * 0.5f, ih = 678.f * 9.f / 16.f;
    int in = ps4_game_mouse_map(0.5f, (iy + ih * 0.5f) / 466.f, 678.f, 466.f, &x, &y);
    snprintf(why, sizeof(why), "in=%d (%g, %g)", in, x, y);
    check("image area: the moved image's centre maps to (480, 270)", in && near(x, 480.f) && near(y, 270.f), why);
    in = ps4_game_mouse_map(0.05f, 60.f / 466.f, 678.f, 466.f, &x, &y);
    snprintf(why, sizeof(why), "in=%d (%g, %g)", in, x, y);
    check("image area: a point above the moved image (under the camera) is outside", !in, why);
    in = ps4_game_mouse_unmap(480.f, 19.f, 678.f, 466.f, &nx, &ny); // the pause button's centre
    snprintf(why, sizeof(why), "in=%d (%g, %g)", in, nx * 678.f, ny * 466.f);
    check("image area: the pause button sits in the moved image",
          in && near(nx * 678.f, 339.f) && near(ny * 466.f, iy + 19.f * ih / 540.f), why);
    int ok = 1;
    for (float lx = 0.f; lx < 960.f; lx += 119.5f) {
        for (float ly = 0.f; ly < 540.f; ly += 67.25f) {
            ps4_game_mouse_unmap(lx, ly, 678.f, 466.f, &nx, &ny);
            ok &= ps4_game_mouse_map(nx, ny, 678.f, 466.f, &x, &y) && fabsf(x - lx) < 0.05f && fabsf(y - ly) < 0.05f;
        }
    }
    check("image area: unmap/map round trip", ok, "a point moved");
    // Tabletop posture (portrait 669x951, the image above the fold): the lower half is outside the image.
    ps4_game_mouse_set_image_area(0.f, 0.f, 1.f, 455.5f / 951.f);
    in = ps4_game_mouse_map(0.5f, 700.f / 951.f, 669.f, 951.f, &x, &y);
    check("image area: a finger below the fold is outside the image", !in, "");
    in = ps4_game_mouse_map(0.5f, 227.75f / 951.f, 669.f, 951.f, &x, &y);
    snprintf(why, sizeof(why), "in=%d (%g, %g)", in, x, y);
    check("image area: the upper half's centre is the image centre", in && near(x, 480.f) && near(y, 270.f), why);
    check("image area: an area outside the view is refused", ps4_game_mouse_set_image_area(0.5f, 0.f, 0.8f, 1.f) == -1, "");
    in = ps4_game_mouse_map(0.5f, 0.5f, 1280.f, 720.f, &x, &y);
    check("image area: after a refused area the whole view is used", in && near(x, 480.f) && near(y, 270.f), "");
    check("image area: the whole view resets", ps4_game_mouse_set_image_area(0.f, 0.f, 1.f, 1.f) == 0, "");
}

static void script_checks(void) {
    Ps4GameMouseStep st[8];
    char err[160];
    int n = ps4_game_mouse_script_parse("move@1000:100,200,click@1500:480.5,270,rclick@1600:1,2,down@1700,up@1800,"
                                        "wheel@1900:-3,leave@2000",
                                        st, 8, err, sizeof(err));
    check("script: all step kinds parse", n == 7 && st[0].kind == PS4_MOUSE_STEP_MOVE && st[0].at_ms == 1000 &&
                                               near(st[0].x, 100.f) && near(st[0].y, 200.f) &&
                                               st[1].kind == PS4_MOUSE_STEP_CLICK && near(st[1].x, 480.5f) &&
                                               st[2].kind == PS4_MOUSE_STEP_RCLICK && st[3].kind == PS4_MOUSE_STEP_DOWN &&
                                               st[4].kind == PS4_MOUSE_STEP_UP && st[5].kind == PS4_MOUSE_STEP_WHEEL &&
                                               st[5].wheel == -3 && st[6].kind == PS4_MOUSE_STEP_LEAVE &&
                                               st[6].at_ms == 2000,
          err);
    check("script: empty text has no steps", ps4_game_mouse_script_parse("", st, 8, err, sizeof(err)) == 0, err);
    static const struct {
        const char *name, *text, *expect;
    } bad[] = {
        {"unknown step", "hover@10:1,2", "unknown step"},
        {"missing time", "move:1,2", "expected @"},
        {"missing position", "move@10", "expected :X,Y"},
        {"half a position", "click@10:5", "expected :X,Y"},
        {"x outside the layout", "move@10:960,5", "outside the 960x540"},
        {"y outside the layout", "move@10:5,-1", "outside the 960x540"},
        {"zero wheel", "wheel@10:0", "wheel steps"},
        {"wheel without steps", "wheel@10", "expected :N"},
        {"text after a step", "up@10x", "unexpected text"},
        {"trailing comma", "up@10,", "trailing ','"},
        {"too many steps", "up@1,up@2,up@3,up@4,up@5,up@6,up@7,up@8,up@9", "too many steps"},
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        err[0] = '\0';
        n = ps4_game_mouse_script_parse(bad[i].text, st, 8, err, sizeof(err));
        char why[256];
        snprintf(why, sizeof(why), "n=%d err='%s', expected '%s'", n, err, bad[i].expect);
        check(bad[i].name, n == -1 && strstr(err, bad[i].expect) != NULL, why);
    }
}

static void poll_checks(void) {
    Ps4GameMouseSite site = PS4_GAME_MOUSE_SITE("test site");
    Ps4GameMouseFrame f;
    char why[160];
    ps4_game_mouse_reset_for_test();
    g_config.effective.game_mouse = 1;
    // Events before the site was ever polled are dropped (fresh site); the position is kept.
    ps4_game_mouse_host_event(0.5f, 0.5f, 1280.f, 720.f, PS4_GAME_MOUSE_LEFT, 0.f);
    ps4_game_mouse_host_event(0.5f, 0.5f, 1280.f, 720.f, 0, 0.f);
    ps4_game_mouse_poll(&site, &f);
    snprintf(why, sizeof(why), "enabled=%d inside=%d moved=%d pressed=%d (%g,%g)", f.enabled, f.inside, f.moved,
             f.pressed, f.x, f.y);
    check("fresh site: position known, earlier press dropped", f.enabled && f.inside && !f.moved && !f.pressed &&
                                                                  near(f.x, 480.f) && near(f.y, 270.f),
          why);
    advance_ms(16);
    ps4_game_mouse_host_event(0.25f, 0.5f, 1280.f, 720.f, 0, 0.f);
    ps4_game_mouse_poll(&site, &f);
    snprintf(why, sizeof(why), "moved=%d (%g,%g)", f.moved, f.x, f.y);
    check("a move is reported once", f.moved && near(f.x, 240.f), why);
    advance_ms(16);
    ps4_game_mouse_poll(&site, &f);
    check("no move on the next poll", !f.moved && near(f.x, 240.f), why);
    advance_ms(16);
    ps4_game_mouse_host_event(0.75f, 0.25f, 1280.f, 720.f, PS4_GAME_MOUSE_LEFT, 0.f);
    ps4_game_mouse_host_event(0.75f, 0.25f, 1280.f, 720.f, PS4_GAME_MOUSE_LEFT, 0.f);
    ps4_game_mouse_poll(&site, &f);
    snprintf(why, sizeof(why), "pressed=%d at (%g,%g)", f.pressed, f.press_x, f.press_y);
    check("a left press is reported with its position (held button: one press)",
          f.pressed && near(f.press_x, 720.f) && near(f.press_y, 135.f), why);
    advance_ms(16);
    ps4_game_mouse_host_event(0.75f, 0.25f, 1280.f, 720.f, 0, 2.5f);
    ps4_game_mouse_poll(&site, &f);
    snprintf(why, sizeof(why), "pressed=%d wheel=%d", f.pressed, f.wheel);
    check("release is not a press; 2.5 wheel steps give 2 now", !f.pressed && f.wheel == 2, why);
    advance_ms(16);
    ps4_game_mouse_host_event(0.75f, 0.25f, 1280.f, 720.f, 0, 0.6f);
    ps4_game_mouse_poll(&site, &f);
    snprintf(why, sizeof(why), "wheel=%d", f.wheel);
    check("wheel fractions accumulate (0.5 + 0.6 -> 1 step)", f.wheel == 1, why);
    advance_ms(16);
    ps4_game_mouse_host_event(0.75f, 0.25f, 1280.f, 720.f, PS4_GAME_MOUSE_RIGHT, 0.f);
    ps4_game_mouse_poll(&site, &f);
    check("a right press is reported", f.rpressed && !f.pressed, "");
    advance_ms(16);
    ps4_game_mouse_host_event(0.75f, 0.25f, 1280.f, 720.f, 0, 0.f);
    ps4_game_mouse_host_event(0.05f, 0.5f, 2000.f, 720.f, PS4_GAME_MOUSE_LEFT, 3.f);
    ps4_game_mouse_poll(&site, &f);
    snprintf(why, sizeof(why), "inside=%d moved=%d pressed=%d wheel=%d", f.inside, f.moved, f.pressed, f.wheel);
    check("in a pillarbox bar: outside, no press, no wheel", !f.inside && !f.moved && !f.pressed && !f.wheel, why);
    ps4_game_mouse_host_event(0.5f, 0.5f, 1280.f, 720.f, 0, 0.f);
    advance_ms(400);
    ps4_game_mouse_host_event(0.5f, 0.5f, 1280.f, 720.f, PS4_GAME_MOUSE_LEFT, 0.f);
    ps4_game_mouse_host_event(0.5f, 0.5f, 1280.f, 720.f, 0, -4.f);
    ps4_game_mouse_poll(&site, &f);
    snprintf(why, sizeof(why), "pressed=%d wheel=%d", f.pressed, f.wheel);
    check("a site not polled for 400 ms starts fresh (press and wheel from before dropped)", !f.pressed && !f.wheel,
          why);
    advance_ms(16);
    ps4_game_mouse_leave();
    ps4_game_mouse_poll(&site, &f);
    check("leave: outside", f.enabled && !f.inside, "");
    advance_ms(16);
    g_config.effective.game_mouse = 0;
    ps4_game_mouse_host_event(0.3f, 0.3f, 1280.f, 720.f, PS4_GAME_MOUSE_LEFT, 1.f);
    ps4_game_mouse_poll(&site, &f);
    check("[input] mouse = false: nothing reported", !f.enabled && !f.inside && !f.moved && !f.pressed && !f.wheel,
          "");
    advance_ms(16);
    g_config.effective.game_mouse = 1;
    ps4_game_mouse_host_event(0.3f, 0.3f, 1280.f, 720.f, 0, 0.f);
    ps4_game_mouse_poll(&site, &f);
    check("switching back on does not replay events from while it was off", f.enabled && !f.pressed && !f.wheel, "");
}

static void script_replay_checks(void) {
    Ps4GameMouseSite site = PS4_GAME_MOUSE_SITE("script site");
    Ps4GameMouseFrame f;
    char why[160];
    ps4_game_mouse_reset_for_test();
    g_config.effective.game_mouse = 1;
    setenv("PS4_MOUSE_SCRIPT", "move@1000:100,200,click@1100:300,50.5,wheel@1200:2,rclick@1300:10,10,leave@1400", 1);
    g_now_us = 900000;
    ps4_game_mouse_poll(&site, &f); // loads the script, nothing due
    check("script: nothing before the first step", f.enabled && !f.inside, "");
    g_now_us = 1000000;
    ps4_game_mouse_poll(&site, &f);
    snprintf(why, sizeof(why), "inside=%d moved=%d (%g,%g)", f.inside, f.moved, f.x, f.y);
    check("script: move goes through the window mapping to the layout point",
          f.inside && f.moved && near(f.x, 100.f) && near(f.y, 200.f), why);
    g_now_us = 1100000;
    ps4_game_mouse_poll(&site, &f);
    snprintf(why, sizeof(why), "pressed=%d at (%g,%g)", f.pressed, f.press_x, f.press_y);
    check("script: click moves and presses", f.moved && f.pressed && near(f.press_x, 300.f) && near(f.press_y, 50.5f),
          why);
    g_now_us = 1180000;
    ps4_game_mouse_poll(&site, &f);
    check("script: release after 80 ms is not a press", !f.pressed, "");
    g_now_us = 1200000;
    ps4_game_mouse_poll(&site, &f);
    snprintf(why, sizeof(why), "wheel=%d", f.wheel);
    check("script: wheel steps", f.wheel == 2, why);
    g_now_us = 1300000;
    ps4_game_mouse_poll(&site, &f);
    check("script: right click", f.rpressed && !f.pressed, "");
    g_now_us = 1400000;
    ps4_game_mouse_poll(&site, &f);
    check("script: leave", !f.inside, "");
    unsetenv("PS4_MOUSE_SCRIPT");
}

/* --- synthetic guest memory for the list state and the hooks --- */
// A layout point inside main-menu row i while the cursor is on row cur (the selected row is
// drawn large: rows start at 10 + 46 * i, the selected one is 93 high, see ps4_p3d_menu_mouse.c).
#define MM_X 100.f
static float mm_y(int i, int cur) {
    const float top = 10.f + 46.f * (float)i + (i > cur ? 47.f : 0.f);
    return top + (i == cur ? 46.5f : 23.f);
}

#define GUEST_SIZE (1u << 20)
static uint8_t g_guest[GUEST_SIZE];
static GuestContext g_ctx;

static void wr32(uint64_t a, uint32_t v) {
    memcpy(g_guest + a, &v, 4);
}
static void wr64(uint64_t a, uint64_t v) {
    memcpy(g_guest + a, &v, 8);
}
static uint32_t rd32(uint64_t a) {
    uint32_t v;
    memcpy(&v, g_guest + a, 4);
    return v;
}

static void make_list(uint64_t st, int rows, int count, int row, int top) {
    memset(g_guest + st, 0, 0x60);
    wr32(st + 0x44, (uint32_t)rows);
    wr32(st + 0x48, 2); // margin, as the game's list init sets it
    wr32(st + 0x50, (uint32_t)count);
    wr32(st + 0x54, (uint32_t)row);
    wr32(st + 0x58, (uint32_t)top);
}

static void list_checks(void) {
    const uint64_t st = 0x20000;
    P3dListState ls;
    const char *why = "";
    char text[160];
    memset(&g_ctx, 0, sizeof(g_ctx));
    g_ctx.mem_base = g_guest;
    g_ctx.mem_size = GUEST_SIZE;
    make_list(st, 10, 6, 2, 0);
    check("list read: valid state", p3d_list_read(&g_ctx, st, &ls, &why) == 0 && ls.count == 6 && ls.rows == 10 &&
                                        p3d_list_cursor(&ls) == 2,
          why);
    make_list(st, 10, 6, 6, 0);
    check("list read: cursor past the last item rejected", p3d_list_read(&g_ctx, st, &ls, &why) == -1, "accepted");
    make_list(st, 0, 6, 0, 0);
    check("list read: zero rows rejected", p3d_list_read(&g_ctx, st, &ls, &why) == -1, "accepted");
    check("list read: address outside guest memory rejected",
          p3d_list_read(&g_ctx, GUEST_SIZE - 0x20, &ls, &why) == -1 && p3d_list_read(&g_ctx, 0x100, &ls, &why) == -1,
          "accepted");
    // Cursor steps as the game's own next/previous: a 20-item list, 5 visible rows, margin 2.
    static const struct {
        int row, top, dir, moved, want_row, want_top;
    } steps[] = {
        {0, 0, 1, 1, 1, 0},   // the row moves first
        {2, 0, 1, 1, 2, 1},   // at rows - margin the list scrolls
        {2, 15, 1, 1, 3, 15}, // list at its end: the row moves on
        {4, 15, 1, 0, 4, 15}, // last item: no wrap
        {4, 15, -1, 1, 3, 15},
        {2, 15, -1, 1, 2, 14}, // at the margin the list scrolls back
        {2, 0, -1, 1, 1, 0},   // list at its start: the row moves on
        {0, 0, -1, 0, 0, 0},   // first item: no wrap
    };
    int ok = 1;
    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
        make_list(st, 5, 20, steps[i].row, steps[i].top);
        p3d_list_read(&g_ctx, st, &ls, &why);
        const int moved = p3d_list_step(&g_ctx, &ls, steps[i].dir);
        const int row = (int)rd32(st + 0x54), top = (int)rd32(st + 0x58);
        if (moved != steps[i].moved || row != steps[i].want_row || top != steps[i].want_top) {
            snprintf(text, sizeof(text), "case %zu: moved %d row %d top %d, expected %d %d %d", i, moved, row, top,
                     steps[i].moved, steps[i].want_row, steps[i].want_top);
            ok = 0;
        }
    }
    check("cursor steps match the game's next/previous rules (margins, no wrap)", ok, text);
    make_list(st, 5, 20, 1, 3);
    p3d_list_read(&g_ctx, st, &ls, &why);
    check("set row: the cursor row changes, the list does not scroll",
          p3d_list_set_row(&g_ctx, &ls, 4) == 0 && rd32(st + 0x54) == 4 && rd32(st + 0x58) == 3, "wrong state");
    make_list(st, 5, 3, 1, 0);
    p3d_list_read(&g_ctx, st, &ls, &why);
    check("set row: a row past the last item is refused",
          p3d_list_set_row(&g_ctx, &ls, 3) == -1 && p3d_list_set_row(&g_ctx, &ls, 5) == -1 && rd32(st + 0x54) == 1,
          "accepted");
}

static uint32_t pad_only(void);
// The shared list hook as the translated code calls it: rbx = list container (state at +0x10), eax =
// the game's list result, [rbp+8] = the menu's return address. The pad hook: rbx = pad device entry
// (type at +0, index at +4), r13d = its buttons this frame.
static const uint64_t kList = 0x31000, kStack = 0x40000, kPad0 = 0x50000, kPad1 = 0x50100;
#define MAIN_MENU_CALLER 0x153d69ull
#define ROW (kList + 0x10 + 0x54)

static void list_setup(uint64_t caller, int rows, int count, int cursor) {
    make_list(kList + 0x10, rows, count, cursor, 0);
    memset(&g_ctx, 0, sizeof(g_ctx));
    g_ctx.mem_base = g_guest;
    g_ctx.mem_size = GUEST_SIZE;
    wr64(kStack + 8, caller);
    memset(g_guest + kPad0, 0, 0x200);
    wr32(kPad1, 1); // a device entry of another type
}

static uint32_t pad_only(void) {
    g_ctx.rbx = 0x50000;
    g_ctx.r13 = 0;
    ps4_hook_p3d_pad_virtual(&g_ctx);
    return (uint32_t)g_ctx.r13;
}

// One frame: the pad update (returns the buttons the game sees for pad 0), then the menu's list update.
static uint32_t frame(uint32_t pad_buttons, uint32_t list_result, uint64_t *moved) {
    g_ctx.rbx = kPad1;
    g_ctx.r13 = 0;
    ps4_hook_p3d_pad_virtual(&g_ctx);
    const uint64_t other = g_ctx.r13;
    g_ctx.rbx = kPad0;
    g_ctx.r13 = pad_buttons;
    ps4_hook_p3d_pad_virtual(&g_ctx);
    const uint32_t seen = (uint32_t)g_ctx.r13;
    g_ctx.rbx = kList;
    g_ctx.rbp = kStack;
    g_ctx.rax = list_result;
    ps4_hook_p3d_list_update(&g_ctx);
    *moved = g_ctx.rax;
    advance_ms(16);
    return other ? 0xffffffffu : seen; // buttons on another device entry are an error
}

// View fractions of a layout point in a 1280x720 window.
static void at(float lx, float ly, int buttons) {
    float nx, ny;
    ps4_game_mouse_unmap(lx, ly, 1280.f, 720.f, &nx, &ny);
    ps4_game_mouse_host_event(nx, ny, 1280.f, 720.f, buttons, 0.f);
}

static uint32_t rd32(uint64_t a);
#define mm_y_cur(i) mm_y((i), (int)rd32(0x31000 + 0x10 + 0x54))

static void main_menu_checks(void) {
    uint64_t moved;
    uint32_t pad;
    char why[200];
    ps4_game_mouse_reset_for_test();
    g_config.effective.game_mouse = 1;

    // A list this profile has no layout for: untouched, and its frames do not use up mouse events.
    list_setup(0x123456, 10, 6, 0);
    frame(0, 0, &moved);
    at(MM_X, mm_y_cur(2), 0);
    pad = frame(0, 0, &moved);
    check("unknown list caller: nothing changes", moved == 0 && pad == 0 && rd32(ROW) == 0, "state changed");

    list_setup(MAIN_MENU_CALLER, 10, 6, 0);
    frame(0, 0, &moved); // the site becomes active
    at(MM_X, mm_y_cur(3), 0);  // over COLLECTION (item 3)
    pad = frame(0, 0, &moved);
    snprintf(why, sizeof(why), "moved=0x%llx row=%u pad=0x%x", (unsigned long long)moved, rd32(ROW), pad);
    check("main menu: hover selects the item and returns the list's 'next' code", moved == 1 && rd32(ROW) == 3 &&
                                                                                      pad == 0,
          why);
    pad = frame(0, 0, &moved);
    check("main menu: a still mouse does not keep moving the cursor", moved == 0 && rd32(ROW) == 3, why);
    at(MM_X, mm_y_cur(1), 0);
    frame(0, 0, &moved);
    snprintf(why, sizeof(why), "moved=0x%llx row=%u", (unsigned long long)moved, rd32(ROW));
    check("main menu: hovering an earlier item returns the 'previous' code", moved == 2 && rd32(ROW) == 1, why);
    // The pad moves the cursor (the game wrote row 4 and returned 1); the still mouse must not undo it.
    wr32(ROW, 4);
    frame(0, 1, &moved);
    check("main menu: pad navigation is not overridden by a still mouse", moved == 1 && rd32(ROW) == 4, why);
    at(MM_X, mm_y_cur(5), PS4_GAME_MOUSE_LEFT); // click on SYSTEM (item 5)
    at(MM_X, mm_y_cur(5), 0);
    pad = frame(0x4, 0, &moved);
    snprintf(why, sizeof(why), "moved=0x%llx row=%u pad=0x%x", (unsigned long long)moved, rd32(ROW), pad);
    check("main menu: a click selects the clicked item at once", moved == 1 && rd32(ROW) == 5 && pad == 0x4, why);
    pad = frame(0x4, 0, &moved);
    snprintf(why, sizeof(why), "pad=0x%x", pad);
    check("main menu: ... and Cross is pressed for pad 0 on the next frame (other buttons kept)", pad == 0x84, why);
    pad = frame(0x4, 0, &moved);
    check("main menu: the Cross press lasts one frame", pad == 0x4, why);
    at(700.f, 320.f, PS4_GAME_MOUSE_LEFT); // click beside the items
    at(700.f, 320.f, 0);
    frame(0, 0, &moved);
    pad = frame(0, 0, &moved);
    snprintf(why, sizeof(why), "moved=0x%llx row=%u pad=0x%x", (unsigned long long)moved, rd32(ROW), pad);
    check("main menu: a click outside the items does nothing", moved == 0 && pad == 0 && rd32(ROW) == 5, why);
    ps4_game_mouse_host_event(0.9f, 0.9f, 1280.f, 720.f, 0, -2.f);
    frame(0, 0, &moved);
    snprintf(why, sizeof(why), "moved=0x%llx row=%u", (unsigned long long)moved, rd32(ROW));
    check("main menu: wheel up two steps moves the cursor up two items", moved == 2 && rd32(ROW) == 3, why);
    ps4_game_mouse_host_event(0.9f, 0.9f, 1280.f, 720.f, 0, 9.f);
    frame(0, 0, &moved);
    check("main menu: the wheel stops at the last item", moved == 1 && rd32(ROW) == 5, why);
    ps4_game_mouse_host_event(0.9f, 0.9f, 1280.f, 720.f, 0, 1.f);
    frame(0, 0, &moved);
    check("main menu: the wheel does not wrap", moved == 0 && rd32(ROW) == 5, why);
    ps4_game_mouse_host_event(0.9f, 0.9f, 1280.f, 720.f, PS4_GAME_MOUSE_RIGHT, 0.f);
    ps4_game_mouse_host_event(0.9f, 0.9f, 1280.f, 720.f, 0, 0.f);
    frame(0, 0, &moved);
    pad = frame(0, 0, &moved);
    snprintf(why, sizeof(why), "pad=0x%x", pad);
    check("main menu: a right click presses Circle (back) on the next frame", pad == 0x10, why);
    pad = frame(0, 0, &moved);
    check("main menu: back is not repeated", pad == 0, why);

    // The port's seventh item (QUIT, games/p3d/p3d_main_menu.c) below SYSTEM.
    wr32(kList + 0x10 + 0x50, 7);
    at(MM_X, mm_y_cur(6), 0);
    frame(0, 0, &moved);
    snprintf(why, sizeof(why), "moved=0x%llx row=%u", (unsigned long long)moved, rd32(ROW));
    check("main menu with QUIT: hovering the row below SYSTEM selects item 6", moved == 1 && rd32(ROW) == 6, why);
    at(MM_X, mm_y_cur(5), 0);
    frame(0, 0, &moved);
    check("main menu with QUIT: ... and SYSTEM again above it", moved == 2 && rd32(ROW) == 5, why);
    wr32(kList + 0x10 + 0x50, 6);

    // Off: nothing changes.
    g_config.effective.game_mouse = 0;
    at(MM_X, mm_y_cur(1), 0);
    frame(0, 0, &moved);
    at(MM_X, mm_y_cur(1), PS4_GAME_MOUSE_LEFT);
    at(MM_X, mm_y_cur(1), 0);
    frame(0, 0, &moved);
    pad = frame(0, 0, &moved);
    check("main menu: [input] mouse = false changes nothing", moved == 0 && pad == 0 && rd32(ROW) == 5,
          "state changed");
    g_config.effective.game_mouse = 1;

    // Unexpected guest state: one ERROR, the menu's state is left alone, the mouse stays off there.
    at(MM_X, mm_y_cur(1), 0);
    frame(0, 0, &moved);
    const uint32_t row_before = rd32(ROW);
    wr32(kList + 0x10 + 0x50, 8); // 8 items: not the main menu this layout was measured for
    at(MM_X, mm_y_cur(3), 0);
    frame(0, 0, &moved);
    wr32(kList + 0x10 + 0x50, 6);
    at(MM_X, mm_y_cur(5), PS4_GAME_MOUSE_LEFT);
    at(MM_X, mm_y_cur(5), 0);
    frame(0, 0, &moved);
    pad = frame(0, 0, &moved);
    snprintf(why, sizeof(why), "moved=0x%llx row %u -> %u pad=0x%x", (unsigned long long)moved, row_before, rd32(ROW),
             pad);
    check("main menu: an unexpected item count disables the mouse there without writing",
          moved == 0 && pad == 0 && row_before == rd32(ROW), why);
}


// Song list: 5 rows of 78 from y = 113 at x >= 400, cursor row moves, list scrolls at its margins.
#define SONG_CALLER 0x1ae4bcull
#define TOP (kList + 0x10 + 0x58)
static void song_list_checks(void) {
    uint64_t moved;
    uint32_t pad;
    char why[200];
    ps4_game_mouse_reset_for_test();
    g_config.effective.game_mouse = 1;
    list_setup(SONG_CALLER, 5, 25, 1);
    wr32(TOP, 2);
    frame(0, 0, &moved);
    at(600.f, 113.f + 78.f * 3 + 30.f, 0); // over visible row 3
    frame(0, 0, &moved);
    snprintf(why, sizeof(why), "moved=%llu row=%u top=%u", (unsigned long long)moved, rd32(ROW), rd32(TOP));
    check("song list: hover moves the cursor row and does not scroll", moved == 1 && rd32(ROW) == 3 && rd32(TOP) == 2,
          why);
    ps4_game_mouse_host_event(0.9f, 0.1f, 1280.f, 720.f, 0, 2.f);
    frame(0, 0, &moved);
    snprintf(why, sizeof(why), "moved=%llu row=%u top=%u", (unsigned long long)moved, rd32(ROW), rd32(TOP));
    check("song list: two wheel steps down scroll the list by two", moved == 1 && rd32(ROW) == 3 && rd32(TOP) == 4, why);
    ps4_game_mouse_host_event(0.9f, 0.1f, 1280.f, 720.f, 0, -3.f);
    frame(0, 0, &moved);
    snprintf(why, sizeof(why), "moved=%llu row=%u top=%u", (unsigned long long)moved, rd32(ROW), rd32(TOP));
    check("song list: three wheel steps up: the row moves to the margin, then the list scrolls",
          moved == 2 && rd32(ROW) == 2 && rd32(TOP) == 2, why);
    at(600.f, 113.f + 78.f * 4 + 10.f, PS4_GAME_MOUSE_LEFT); // click on visible row 4
    at(600.f, 113.f + 78.f * 4 + 10.f, 0);
    frame(0, 0, &moved);
    pad = frame(0, 0, &moved);
    snprintf(why, sizeof(why), "row=%u top=%u pad=0x%x", rd32(ROW), rd32(TOP), pad);
    check("song list: a click puts the cursor on the clicked row and presses Cross", rd32(ROW) == 4 &&
                                                                                      rd32(TOP) == 2 && pad == 0x80,
          why);
    at(300.f, 300.f, PS4_GAME_MOUSE_LEFT); // left of the list
    at(300.f, 300.f, 0);
    frame(0, 0, &moved);
    pad = frame(0, 0, &moved);
    check("song list: a click beside the list does nothing", rd32(ROW) == 4 && pad == 0, why);
    // A short list: rows without an item cannot be hovered or clicked.
    list_setup(SONG_CALLER, 5, 2, 0);
    advance_ms(400);
    frame(0, 0, &moved);
    at(600.f, 113.f + 78.f * 3 + 30.f, PS4_GAME_MOUSE_LEFT);
    at(600.f, 113.f + 78.f * 3 + 30.f, 0);
    frame(0, 0, &moved);
    pad = frame(0, 0, &moved);
    snprintf(why, sizeof(why), "moved=%llu row=%u pad=0x%x", (unsigned long long)moved, rd32(ROW), pad);
    check("song list: an empty row is not selectable", moved == 0 && rd32(ROW) == 0 && pad == 0, why);
}

// Config menu: an option list (item 0 = OK above the list, rows of 36.45 from y = 149.4, value controls at
// x 540..795).
#define CONFIG_CALLER 0x13688aull
static float cfg_y(int row) {
    return 149.4f + 36.45f * (float)row + 18.f;
}
static void option_list_checks(void) {
    uint64_t moved;
    uint32_t p1, p2, p3;
    char why[200];
    ps4_game_mouse_reset_for_test();
    g_config.effective.game_mouse = 1;
    list_setup(CONFIG_CALLER, 9, 27, 2);
    advance_ms(400);
    frame(0, 0, &moved);
    at(300.f, cfg_y(0), 0); // the slot of item 0 (OK is drawn above; the slot shows the section title)
    frame(0, 0, &moved);
    check("config: the slot of item 0 cannot be hovered", moved == 0 && rd32(ROW) == 2, "moved");
    at(300.f, cfg_y(4), 0);
    frame(0, 0, &moved);
    check("config: hover selects a row", moved == 1 && rd32(ROW) == 4, "no move");
    at(700.f, cfg_y(4), PS4_GAME_MOUSE_LEFT); // right half of the value control of the cursor row
    at(700.f, cfg_y(4), 0);
    frame(0, 0, &moved);
    p1 = frame(0, 0, &moved);
    snprintf(why, sizeof(why), "pad=0x%x", p1);
    check("config: a click on the right half of the value control presses Right", p1 == 0x01, why);
    at(560.f, cfg_y(4), PS4_GAME_MOUSE_LEFT);
    at(560.f, cfg_y(4), 0);
    frame(0, 0, &moved);
    p1 = frame(0, 0, &moved);
    check("config: ... on the left half presses Left", p1 == 0x02, why);
    at(300.f, cfg_y(4), PS4_GAME_MOUSE_LEFT); // the row's label
    at(300.f, cfg_y(4), 0);
    frame(0, 0, &moved);
    p1 = frame(0, 0, &moved);
    check("config: a click on a row's label presses nothing", p1 == 0, why);
    at(700.f, cfg_y(6), PS4_GAME_MOUSE_LEFT); // value control of another row: select only
    at(700.f, cfg_y(6), 0);
    frame(0, 0, &moved);
    p1 = frame(0, 0, &moved);
    snprintf(why, sizeof(why), "row=%u pad=0x%x", rd32(ROW), p1);
    check("config: a click on another row's value control only selects that row", rd32(ROW) == 6 && p1 == 0, why);
    at(480.f, 92.f, PS4_GAME_MOUSE_LEFT); // OK
    at(480.f, 92.f, 0);
    frame(0, 0, &moved);
    p1 = frame(0, 0, &moved);
    p2 = frame(0, 0, &moved);
    p3 = frame(0, 0, &moved);
    snprintf(why, sizeof(why), "pads 0x%x 0x%x 0x%x", p1, p2, p3);
    check("config: a click on OK presses Circle (focus OK), then Cross two frames later", p1 == 0x10 && p2 == 0 &&
                                                                                           p3 == 0x80,
          why);
    // OK focused: the list update does not run; the hook sits at the menu's Down test.
    advance_ms(400);
    g_ctx.rax = 0;
    ps4_hook_p3d_config_ok(&g_ctx);
    advance_ms(16);
    at(480.f, 92.f, PS4_GAME_MOUSE_LEFT);
    at(480.f, 92.f, 0);
    g_ctx.rax = 0;
    ps4_hook_p3d_config_ok(&g_ctx);
    const uint64_t al = g_ctx.rax;
    p1 = pad_only();
    snprintf(why, sizeof(why), "al=%llu pad=0x%x", (unsigned long long)al, p1);
    check("config OK focused: a click on OK presses Cross", al == 0 && p1 == 0x80, why);
    advance_ms(16);
    at(300.f, cfg_y(3), 0);
    g_ctx.rax = 0x700;
    ps4_hook_p3d_config_ok(&g_ctx);
    snprintf(why, sizeof(why), "rax=0x%llx", (unsigned long long)g_ctx.rax);
    check("config OK focused: the pointer on the rows answers the Down test", g_ctx.rax == 0x701, why);

    // The game's optional rows can change the absolute indices of the five trailing pages.
    for (int count = 36; count <= 38; count++) {
        list_setup(CONFIG_CALLER, 9, count, 4);
        wr32(TOP, count - 9);
        advance_ms(400);
        frame(0, 0, &moved);
        for (int row = 3; row < 9; ++row) {
            const float x = row == 5 ? 300.f : 700.f;
            at(x, cfg_y(row), 0);
            frame(0, 0, &moved);
            at(x, cfg_y(row), PS4_GAME_MOUSE_LEFT);
            at(x, cfg_y(row), 0);
            frame(0, 0, &moved);
            p1 = frame(0, 0, &moved);
            check("config: only the five action rows confirm across the row", p1 == (row < 4 ? 1u : 0x80u),
                  "incorrect action boundary");
        }
    }

    // CUSTOM: a click on the cursor row toggles it with Cross.
    list_setup(0x18412eull, 10, 29, 1);
    advance_ms(400);
    frame(0, 0, &moved);
    at(300.f, 138.3f + 36.15f * 3 + 18.f, 0);
    frame(0, 0, &moved);
    at(300.f, 138.3f + 36.15f * 3 + 18.f, PS4_GAME_MOUSE_LEFT);
    at(300.f, 138.3f + 36.15f * 3 + 18.f, 0);
    frame(0, 0, &moved);
    p1 = frame(0, 0, &moved);
    snprintf(why, sizeof(why), "row=%u pad=0x%x", rd32(ROW), p1);
    check("custom: hover selects, a click on the cursor row presses Cross (toggle)", rd32(ROW) == 3 && p1 == 0x80, why);
}

// Result screen: a click anywhere presses Cross on the next frame.
static void result_checks(void) {
    uint64_t moved;
    ps4_game_mouse_reset_for_test();
    g_config.effective.game_mouse = 1;
    list_setup(0x123456, 10, 6, 0);
    advance_ms(400);
    ps4_hook_p3d_result_update(&g_ctx);
    advance_ms(16);
    at(500.f, 300.f, PS4_GAME_MOUSE_LEFT);
    at(500.f, 300.f, 0);
    ps4_hook_p3d_result_update(&g_ctx);
    const uint32_t pad = frame(0, 0, &moved);
    check("result screen: a click presses Cross on the next frame", pad == 0x80, "no Cross");
    ps4_hook_p3d_result_update(&g_ctx);
    check("result screen: once", frame(0, 0, &moved) == 0, "repeated");
    // The choice window (list caller 0x167df7, rows of 40 from y = 172, x 266..691) open over the result
    // screen: both updates run every frame; a click beside the window must not continue the result screen.
    list_setup(0x167df7ull, 10, 4, 0);
    advance_ms(400);
    uint32_t over = 0;
    ps4_hook_p3d_result_update(&g_ctx);
    frame(0, 0, &moved);
    at(800.f, 100.f, PS4_GAME_MOUSE_LEFT); // beside the choice window
    at(800.f, 100.f, 0);
    for (int i = 0; i < 3; i++) {
        ps4_hook_p3d_result_update(&g_ctx);
        over |= frame(0, 0, &moved);
    }
    check("choice window over the result screen: a click beside the window presses nothing", over == 0, "Cross pressed");
    at(400.f, 172.f + 40.f * 2 + 20.f, PS4_GAME_MOUSE_LEFT); // third choice
    at(400.f, 172.f + 40.f * 2 + 20.f, 0);
    int presses = 0;
    for (int i = 0; i < 4; i++) {
        ps4_hook_p3d_result_update(&g_ctx);
        presses += frame(0, 0, &moved) == 0x80;
    }
    char why[80];
    snprintf(why, sizeof(why), "row=%u presses=%d", rd32(ROW), presses);
    check("choice window over the result screen: a click on a choice selects it and presses Cross once",
          rd32(ROW) == 2 && presses == 1, why);
}

// Music select menus with their own cursor: the work object is in r12; the hooks answer the game's
// Up / Down repeat tests. The "game" below moves its cursor the way the real code does after a true test.
static const uint64_t kWork = 0x60000;
static void wr16(uint64_t a, int v) {
    const int16_t w = (int16_t)v;
    memcpy(g_guest + a, &w, 2);
}
static int rd16(uint64_t a) {
    int16_t w;
    memcpy(&w, g_guest + a, 2);
    return w;
}
static void work_setup(void) {
    memset(g_guest + kWork, 0, 0x2800);
    memset(&g_ctx, 0, sizeof(g_ctx));
    g_ctx.mem_base = g_guest;
    g_ctx.mem_size = GUEST_SIZE;
    memset(g_guest + kPad0, 0, 0x200);
    wr32(kPad1, 1);
}
static uint32_t pad_frame(void) {
    g_ctx.rbx = kPad0;
    g_ctx.r13 = 0;
    ps4_hook_p3d_pad_virtual(&g_ctx);
    return (uint32_t)g_ctx.r13;
}
// One frame of the game settings menu (cursor int16 at +0x233c, 4 rows). skip: the game's Down moves two.
static uint32_t setting_frame(int skip) {
    const uint32_t pad = pad_frame();
    g_ctx.r12 = kWork;
    g_ctx.rax = 0;
    ps4_hook_p3d_ms_setting_up(&g_ctx);
    if (g_ctx.rax & 0xff) {
        wr16(kWork + 0x233c, rd16(kWork + 0x233c) - 1);
    } else {
        g_ctx.rax = 0;
        ps4_hook_p3d_ms_setting_down(&g_ctx);
        if (g_ctx.rax & 0xff) wr16(kWork + 0x233c, rd16(kWork + 0x233c) + (skip ? 2 : 1));
    }
    advance_ms(16);
    return pad;
}
#define SETTING_CUR rd16(kWork + 0x233c)

static void step_menu_checks(void) {
    char why[200];
    uint32_t pad = 0;
    ps4_game_mouse_reset_for_test();
    g_config.effective.game_mouse = 1;
    work_setup();
    setting_frame(0); // the menu becomes active
    at(200.f, 57.f + 108.f * 3 + 40.f, 0); // over GAME MODE (row 3)
    setting_frame(0);
    const int after1 = SETTING_CUR;
    setting_frame(0);
    setting_frame(0);
    setting_frame(0);
    snprintf(why, sizeof(why), "cursor %d after one frame, %d after four", after1, SETTING_CUR);
    check("step menu: hover moves the game's cursor one row per frame to the hovered row and stops",
          after1 == 1 && SETTING_CUR == 3, why);
    at(200.f, 57.f + 40.f, PS4_GAME_MOUSE_LEFT); // click NEXT (row 0)
    at(200.f, 57.f + 40.f, 0);
    int crossed_early = 0;
    for (int i = 0; i < 3; i++) crossed_early |= setting_frame(0) != 0; // 3 -> 2 -> 1 -> 0
    const int cur_at_goal = SETTING_CUR;
    setting_frame(0);       // cursor on the item: Cross queued
    pad = setting_frame(0); // the pad update of the next frame carries it
    snprintf(why, sizeof(why), "cursor %d, early cross %d, pad 0x%x", cur_at_goal, crossed_early, pad);
    check("step menu: a click steps the cursor to the clicked row, then presses Cross", cur_at_goal == 0 &&
                                                                                        !crossed_early && pad == 0x80,
          why);
    check("step menu: Cross only once", setting_frame(0) == 0 && SETTING_CUR == 0, "repeated");
    ps4_game_mouse_host_event(0.9f, 0.9f, 1280.f, 720.f, 0, 2.f); // wheel down 2, pointer off the rows
    for (int i = 0; i < 4; i++) setting_frame(0);
    snprintf(why, sizeof(why), "cursor %d", SETTING_CUR);
    check("step menu: two wheel steps move the cursor two rows", SETTING_CUR == 2, why);
    // The game skips a row (an entry that cannot be selected): no ping-pong around it.
    wr16(kWork + 0x233c, 0);
    at(200.f, 57.f + 108.f + 40.f, 0); // row 1
    int moves = 0, last = 0;
    for (int i = 0; i < 10; i++) {
        setting_frame(1);
        moves += SETTING_CUR != last;
        last = SETTING_CUR;
    }
    snprintf(why, sizeof(why), "cursor %d after %d moves", SETTING_CUR, moves);
    check("step menu: when the game steps over the hovered row the hook gives up", SETTING_CUR == 2 && moves == 1, why);
    ps4_game_mouse_host_event(0.9f, 0.9f, 1280.f, 720.f, PS4_GAME_MOUSE_RIGHT, 0.f);
    ps4_game_mouse_host_event(0.9f, 0.9f, 1280.f, 720.f, 0, 0.f);
    setting_frame(0);
    pad = setting_frame(0);
    check("step menu: a right click presses Circle", pad == 0x10, "no Circle");
    g_config.effective.game_mouse = 0;
    at(200.f, 57.f + 40.f, PS4_GAME_MOUSE_LEFT);
    at(200.f, 57.f + 40.f, 0);
    for (int i = 0; i < 4; i++) pad |= setting_frame(0);
    check("step menu: [input] mouse = false changes nothing", SETTING_CUR == 2 && pad == 0x10, "state changed");
    g_config.effective.game_mouse = 1;
    wr16(kWork + 0x233c, 9); // not a cursor of this menu
    at(200.f, 57.f + 108.f * 3 + 40.f, 0);
    setting_frame(0);
    wr16(kWork + 0x233c, 1);
    at(200.f, 57.f + 108.f * 2 + 40.f, 0);
    for (int i = 0; i < 3; i++) setting_frame(0);
    check("step menu: an unexpected cursor value disables the mouse for that menu", SETTING_CUR == 1, "it kept acting");

    // Dancer entries: row cursor int16 +0xabc, entry byte +0xabe, last row int16 +0x20b8; index = 2*(row-1)+entry.
    work_setup();
    wr16(kWork + 0x20b8, 2); // NEXT, MAIN DANCER, PARTNER 01
    wr16(kWork + 0xabc, 1);
    advance_ms(400);
    g_ctx.r12 = kWork;
    g_ctx.rax = 0;
    ps4_hook_p3d_ms_entries_up(&g_ctx);
    advance_ms(16);
    at(300.f, 57.f + 108.f * 2 + 70.f, 0); // PARTNER 01 "Costume Settings": index 3; the cursor is on index 0
    g_ctx.rax = 0;
    ps4_hook_p3d_ms_entries_up(&g_ctx);
    const uint64_t up = g_ctx.rax;
    g_ctx.rax = 0;
    ps4_hook_p3d_ms_entries_down(&g_ctx);
    snprintf(why, sizeof(why), "up=%llu down=%llu", (unsigned long long)up, (unsigned long long)g_ctx.rax);
    check("dancer entries: hovering a later entry answers the Down test", up == 0 && g_ctx.rax == 1, why);
    advance_ms(16);
    wr16(kWork + 0xabc, 0); // on NEXT: no entries
    at(300.f, 57.f + 108.f + 30.f, 0);
    g_ctx.rax = 0;
    ps4_hook_p3d_ms_entries_up(&g_ctx);
    const uint64_t up2 = g_ctx.rax;
    g_ctx.rax = 0;
    ps4_hook_p3d_ms_entries_down(&g_ctx);
    check("dancer entries: nothing while the row cursor is on NEXT", up2 == 0 && g_ctx.rax == 0, "forced");

    // A track without dancers: the rows menu has only NEXT (last row index 0) and the game runs neither
    // Up nor Down test; the hook at its Triangle test takes the click.
    work_setup();
    advance_ms(400);
    g_ctx.r12 = kWork;
    g_ctx.rax = 0;
    ps4_hook_p3d_ms_rows_single(&g_ctx);
    advance_ms(16);
    at(300.f, 111.f, PS4_GAME_MOUSE_LEFT);
    at(300.f, 111.f, 0);
    g_ctx.rax = 0;
    ps4_hook_p3d_ms_rows_single(&g_ctx);
    const uint64_t tri = g_ctx.rax;
    pad = pad_frame();
    snprintf(why, sizeof(why), "triangle test=%llu pad=0x%x", (unsigned long long)tri, pad);
    check("single-row menu: a click on NEXT presses Cross (the Triangle test itself is not answered)", tri == 0 &&
                                                                                                    pad == 0x80,
          why);
    wr16(kWork + 0x20b8, 2); // three rows: the step hooks own the menu, this hook stays quiet
    advance_ms(16);
    at(300.f, 111.f, PS4_GAME_MOUSE_LEFT);
    at(300.f, 111.f, 0);
    g_ctx.rax = 0;
    ps4_hook_p3d_ms_rows_single(&g_ctx);
    check("single-row hook: quiet when the menu has several rows", pad_frame() == 0, "pressed");
}

// Yes / No choice: ebx = current choice (0 Yes, 1 No); Up test hook, then Down test hook.
static void yesno_checks(void) {
    char why[200];
    ps4_game_mouse_reset_for_test();
    g_config.effective.game_mouse = 1;
    work_setup();
    advance_ms(400);
    g_ctx.rbx = 1;
    g_ctx.rax = 0x5500;
    ps4_hook_p3d_yesno_up(&g_ctx); // active
    advance_ms(16);
    at(700.f, 350.f, 0); // over Yes
    g_ctx.rbx = 1;
    g_ctx.rax = 0x5500;
    ps4_hook_p3d_yesno_up(&g_ctx);
    snprintf(why, sizeof(why), "rax=0x%llx", (unsigned long long)g_ctx.rax);
    check("yes/no: hovering Yes while on No answers the Up test (upper rax kept)", g_ctx.rax == 0x5501, why);
    advance_ms(16);
    at(700.f, 390.f, 0); // over No, the game is now on Yes
    g_ctx.rbx = 0;
    g_ctx.rax = 0;
    ps4_hook_p3d_yesno_up(&g_ctx);
    const uint64_t up = g_ctx.rax;
    g_ctx.rax = 0;
    ps4_hook_p3d_yesno_down(&g_ctx);
    snprintf(why, sizeof(why), "up=%llu down=%llu", (unsigned long long)up, (unsigned long long)g_ctx.rax);
    check("yes/no: hovering No while on Yes answers the Down test", up == 0 && g_ctx.rax == 1, why);
    advance_ms(16);
    at(700.f, 391.f, PS4_GAME_MOUSE_LEFT); // click No while on No
    at(700.f, 391.f, 0);
    g_ctx.rbx = 1;
    g_ctx.rax = 0;
    ps4_hook_p3d_yesno_up(&g_ctx);
    const uint64_t up3 = g_ctx.rax;
    g_ctx.rax = 0;
    ps4_hook_p3d_yesno_down(&g_ctx);
    const uint32_t pad = pad_frame();
    snprintf(why, sizeof(why), "up=%llu down=%llu pad=0x%x", (unsigned long long)up3, (unsigned long long)g_ctx.rax, pad);
    check("yes/no: a click on the current choice presses Cross without moving", up3 == 0 && g_ctx.rax == 0 && pad == 0x80,
          why);
    advance_ms(16);
    at(700.f, 300.f, PS4_GAME_MOUSE_LEFT); // click above the choices
    at(700.f, 300.f, 0);
    g_ctx.rbx = 1;
    g_ctx.rax = 0;
    ps4_hook_p3d_yesno_up(&g_ctx);
    check("yes/no: a click outside the choices does nothing", g_ctx.rax == 0 && pad_frame() == 0, "acted");
}

// A press and release between two frames.
static void tap(float x, float y) {
    at(x, y, PS4_GAME_MOUSE_LEFT);
    at(x, y, 0);
}

// SORT menu of the song list: work object in rbx, cursor int16 at +0x2748 (4 rows, 40.2 apart from
// y = 192, x 60..265), open flag at +0x274a; hooks at its Up and Down repeat tests.
static uint32_t sort_frame(void) {
    const uint32_t pad = pad_frame();
    g_ctx.rbx = kWork;
    g_ctx.rax = 0;
    ps4_hook_p3d_ms_sort_up(&g_ctx);
    if (g_ctx.rax & 0xff) {
        wr16(kWork + 0x2748, rd16(kWork + 0x2748) - 1);
    } else {
        g_ctx.rax = 0;
        ps4_hook_p3d_ms_sort_down(&g_ctx);
        if (g_ctx.rax & 0xff) wr16(kWork + 0x2748, rd16(kWork + 0x2748) + 1);
    }
    advance_ms(16);
    return pad;
}
static void sort_menu_checks(void) {
    char why[160];
    ps4_game_mouse_reset_for_test();
    g_config.effective.game_mouse = 1;
    work_setup();
    memset(g_guest + kWork, 0, 0x2800);
    g_guest[kWork + 0x274a] = 1;
    advance_ms(400);
    sort_frame(); // active
    at(160.f, 192.f + 40.2f * 2 + 20.f, 0); // over Name (row 2)
    int steps = 0;
    for (int i = 0; i < 6; i++) {
        const int before = rd16(kWork + 0x2748);
        sort_frame();
        steps += rd16(kWork + 0x2748) != before;
    }
    snprintf(why, sizeof(why), "cursor=%d steps=%d", rd16(kWork + 0x2748), steps);
    check("sort menu: hovering Name steps the game's cursor down to it and stops", rd16(kWork + 0x2748) == 2 && steps == 2,
          why);
    tap(160.f, 192.f + 20.f); // Default (row 0)
    uint32_t pads = 0;
    int presses = 0;
    for (int i = 0; i < 8; i++) {
        const uint32_t pad = sort_frame();
        pads |= pad;
        presses += pad == 0x80;
    }
    snprintf(why, sizeof(why), "cursor=%d pads=0x%x presses=%d", rd16(kWork + 0x2748), pads, presses);
    check("sort menu: a click on Default steps up to it, then presses Cross once", rd16(kWork + 0x2748) == 0 &&
                                                                                    pads == 0x80 && presses == 1,
          why);
    tap(500.f, 300.f); // beside the menu
    pads = 0;
    for (int i = 0; i < 4; i++) pads |= sort_frame();
    check("sort menu: a click beside the rows does nothing", pads == 0 && rd16(kWork + 0x2748) == 0, "acted");

    // Notice window: its Cross-pressed test is answered by a click anywhere (upper rax kept), once.
    advance_ms(400);
    g_ctx.rax = 0x7700;
    ps4_hook_p3d_notify_press(&g_ctx); // active
    advance_ms(16);
    tap(480.f, 270.f);
    g_ctx.rax = 0x7700;
    ps4_hook_p3d_notify_press(&g_ctx);
    const uint64_t first = g_ctx.rax;
    advance_ms(16);
    g_ctx.rax = 0x7700;
    ps4_hook_p3d_notify_press(&g_ctx);
    snprintf(why, sizeof(why), "rax=0x%llx then 0x%llx", (unsigned long long)first, (unsigned long long)g_ctx.rax);
    check("notice window: a click answers its Cross test once", first == 0x7701 && g_ctx.rax == 0x7700, why);
}

// Button legend (key help): the game's draw walk as the translated code runs it. 0x13f9a0 keeps its x
// cursor at [rbp - 0x34] and calls 0x13fb80 (rsi = entry, rdx = cursor address) for every visible entry
// from the right edge leftwards; 0x13fb80 moves the cursor left by the entry's width. The tail of
// 0x13f9a0 has r15 = key help object (y at +0x14).
static const uint64_t kHelp = 0x70000, kHelpEntries = 0x71000, kHelpFrame = 0x48000;
typedef struct {
    uint8_t button, label;
    float width;
} TestLegendEntry;
static void wrf(uint64_t a, float v) {
    memcpy(g_guest + a, &v, 4);
}
// Draws entries[0..n) (entries[0] is the rightmost one) from x = 953 at y = 520, then the tail hook.
// legend_frame() also marks the frame as gameplay, which keeps the pad hook's fallback (a click no menu
// hook takes = Cross) out of the legend checks; legend_draw() does not.
static void legend_draw(const TestLegendEntry *entries, int n);
static void legend_frame(const TestLegendEntry *entries, int n) {
    ps4_hook_p3d_gameplay_input(&g_ctx);
    legend_draw(entries, n);
}
static void legend_draw(const TestLegendEntry *entries, int n) {
    float x = 953.f;
    wrf(kHelp + 0x14, 520.f);
    g_ctx.rbp = kHelpFrame;
    wrf(kHelpFrame - 0x34, x);
    for (int i = 0; i < n; i++) {
        const uint64_t e = kHelpEntries + 3u * (uint64_t)i;
        g_guest[e] = entries[i].button;
        g_guest[e + 1] = entries[i].label;
        g_guest[e + 2] = 0;
        g_ctx.rsi = e;
        g_ctx.rdx = kHelpFrame - 0x34;
        ps4_hook_p3d_keyhelp_entry(&g_ctx);
        x -= entries[i].width;
        wrf(kHelpFrame - 0x34, x);
    }
    g_ctx.r15 = kHelp;
    ps4_hook_p3d_keyhelp_end(&g_ctx);
}

// The fallback of the pad hook: clicks on screens no hook owns.
static void fallback_checks(void) {
    char why[200];
    static const TestLegendEntry viewer[] = {{7, 3, 70.f}, {13, 9, 100.f}}; // Back 883..953, a stick entry 783..883
    uint64_t moved;
    ps4_game_mouse_reset_for_test();
    g_config.effective.game_mouse = 1;
    work_setup();
    advance_ms(1000);
    pad_frame(); // the pad update runs every frame
    advance_ms(16);
    tap(480.f, 270.f);
    uint32_t pad = pad_frame();
    advance_ms(16);
    uint32_t pad2 = pad_frame();
    snprintf(why, sizeof(why), "pad=0x%x then 0x%x", pad, pad2);
    check("fallback: with no menu hook active a click presses Cross for one pad update", pad == 0x80 && pad2 == 0, why);
    advance_ms(16);
    at(480.f, 270.f, PS4_GAME_MOUSE_RIGHT);
    at(480.f, 270.f, 0);
    pad = pad_frame();
    snprintf(why, sizeof(why), "pad=0x%x", pad);
    check("fallback: a right click presses Circle", pad == 0x10, why);
    // A legend is drawn (no menu hook): its entries keep their own buttons, the rest of the screen is Cross.
    advance_ms(16);
    legend_draw(viewer, 2);
    pad_frame();
    advance_ms(16);
    tap(918.f, 522.f); // Back
    pad = pad_frame(); // the pad update comes first in a frame: nothing yet
    legend_draw(viewer, 2);
    advance_ms(16);
    pad2 = pad_frame();
    legend_draw(viewer, 2);
    advance_ms(16);
    uint32_t pad3 = pad_frame();
    snprintf(why, sizeof(why), "pad=0x%x 0x%x 0x%x", pad, pad2, pad3);
    check("fallback: a click on a legend entry presses that entry's button only", pad == 0 && pad2 == 0x10 && pad3 == 0,
          why);
    legend_draw(viewer, 2);
    advance_ms(16);
    tap(830.f, 522.f); // the stick entry: no button
    pad = pad_frame();
    legend_draw(viewer, 2);
    advance_ms(16);
    pad |= pad_frame();
    legend_draw(viewer, 2);
    advance_ms(16);
    tap(480.f, 270.f); // beside the legend
    pad2 = pad_frame();
    snprintf(why, sizeof(why), "stick entry 0x%x, beside the legend 0x%x", pad, pad2);
    check("fallback: a legend entry without a button presses nothing; the rest of the screen is Cross", pad == 0 &&
                                                                                                       pad2 == 0x80,
          why);
    // A menu hook that ran in the last frames owns the pointer: a click beside its items is not Cross.
    list_setup(SONG_CALLER, 5, 20, 0);
    advance_ms(400);
    frame(0, 0, &moved);
    tap(100.f, 300.f); // left of the song rows
    pad = 0;
    for (int i = 0; i < 4; i++) pad |= frame(0, 0, &moved);
    snprintf(why, sizeof(why), "pad=0x%x", pad);
    check("fallback: off while a menu hook polls (a click beside the song list presses nothing)", pad == 0, why);
    advance_ms(400); // the menu is gone
    pad_only();
    advance_ms(16);
    tap(100.f, 300.f);
    pad = pad_only();
    snprintf(why, sizeof(why), "pad=0x%x", pad);
    check("fallback: on again once no menu hook ran for a while", pad == 0x80, why);
    // Notes are being judged: clicks must not become note buttons.
    pad = 0;
    const int song_frames_before = g_song_frames;
    for (int i = 0; i < 20; i++) {
        advance_ms(16);
        ps4_hook_p3d_gameplay_input(&g_ctx);
        if (i % 5 == 2) tap(480.f, 270.f);
        if (i == 11) {
            at(480.f, 270.f, PS4_GAME_MOUSE_RIGHT);
            at(480.f, 270.f, 0);
        }
        pad |= pad_only();
    }
    snprintf(why, sizeof(why), "pad=0x%x", pad);
    check("fallback: off while the game judges note input (left and right clicks press nothing)", pad == 0, why);
    snprintf(why, sizeof(why), "%d song frames signalled", g_song_frames - song_frames_before);
    check("every note-input frame signals song play (frame-rate caps above 60, decision 0006)",
          g_song_frames - song_frames_before == 20, why);
    advance_ms(400); // paused or finished: no note input any more
    pad_only();
    advance_ms(16);
    tap(480.f, 270.f);
    pad = pad_only();
    snprintf(why, sizeof(why), "pad=0x%x", pad);
    check("fallback: on again 300 ms after the last note-input frame", pad == 0x80, why);
    g_config.effective.game_mouse = 0;
    advance_ms(16);
    tap(480.f, 270.f);
    pad = pad_only();
    g_config.effective.game_mouse = 1;
    check("fallback: mouse off in config.toml presses nothing", pad == 0, "pressed");
}

static void legend_checks(void) {
    char why[200];
    // The song list's legend: Back 883..953, Sort 803..883, Difficulty 683..803.
    static const TestLegendEntry song[] = {{7, 3, 70.f}, {8, 12, 80.f}, {2, 13, 120.f}};
    ps4_game_mouse_reset_for_test();
    g_config.effective.game_mouse = 1;
    work_setup();
    advance_ms(400);
    legend_frame(song, 3); // active
    advance_ms(16);
    tap(918.f, 522.f);
    legend_frame(song, 3);
    uint32_t pad = pad_frame();
    advance_ms(16);
    legend_frame(song, 3);
    uint32_t pad2 = pad_frame();
    snprintf(why, sizeof(why), "pad=0x%x then 0x%x", pad, pad2);
    check("legend: a tap on [Circle] Back presses Circle for one pad update", pad == 0x10 && pad2 == 0, why);
    advance_ms(16);
    tap(840.f, 530.f);
    legend_frame(song, 3);
    pad = pad_frame();
    snprintf(why, sizeof(why), "pad=0x%x", pad);
    check("legend: a tap on [Square] Sort presses Square", pad == 0x20, why);
    advance_ms(16);
    tap(700.f, 520.f);
    legend_frame(song, 3);
    pad = pad_frame();
    advance_ms(16);
    tap(790.f, 520.f);
    legend_frame(song, 3);
    pad2 = pad_frame();
    snprintf(why, sizeof(why), "left half 0x%x right half 0x%x", pad, pad2);
    check("legend: the d-pad entry's left half presses Left, its right half Right", pad == 0x2 && pad2 == 0x1, why);
    advance_ms(16);
    tap(883.5f, 510.f); // Back starts at 883, where the game's cursor was after drawing it
    legend_frame(song, 3);
    pad = pad_frame();
    advance_ms(16);
    tap(882.5f, 510.f);
    legend_frame(song, 3);
    pad2 = pad_frame();
    snprintf(why, sizeof(why), "at 883.5: 0x%x, at 882.5: 0x%x", pad, pad2);
    check("legend: entries meet at the x the game's cursor had between them", pad == 0x10 && pad2 == 0x20, why);
    advance_ms(16);
    tap(918.f, 501.f); // above the legend's band (520 - 18)
    legend_frame(song, 3);
    pad = pad_frame();
    advance_ms(16);
    tap(600.f, 522.f); // left of the leftmost entry
    legend_frame(song, 3);
    pad |= pad_frame();
    advance_ms(16);
    tap(955.f, 522.f); // right of the legend's right edge
    legend_frame(song, 3);
    pad |= pad_frame();
    snprintf(why, sizeof(why), "pad=0x%x", pad);
    check("legend: taps above, left and right of the entries press nothing", pad == 0, why);

    // A finger that stays down holds the button: one press for the game, however many pad updates run.
    advance_ms(16);
    at(918.f, 522.f, PS4_GAME_MOUSE_LEFT);
    int held = 0;
    for (int i = 0; i < 20; i++) {
        legend_frame(song, 3);
        held += pad_frame() == 0x10;
        if (i % 3 == 0) held += 100 * (pad_frame() == 0x10); // a second pad update before the next draw
        advance_ms(16);
    }
    at(918.f, 522.f, 0);
    legend_frame(song, 3);
    pad = pad_frame();
    snprintf(why, sizeof(why), "held=%d after release 0x%x", held, pad);
    check("legend: the button stays down while the pointer is down and is released with it", held == 20 + 700 && pad == 0,
          why);
    // The screen stops drawing the legend while the finger is still down: the hold ends by itself.
    advance_ms(16);
    at(918.f, 522.f, PS4_GAME_MOUSE_LEFT);
    legend_frame(song, 3);
    pad = pad_frame();
    advance_ms(200);
    pad2 = pad_frame();
    at(918.f, 522.f, 0);
    snprintf(why, sizeof(why), "pad=0x%x then 0x%x", pad, pad2);
    check("legend: a hold ends when the legend is no longer drawn", pad == 0x10 && pad2 == 0, why);

    // Entries the game hides are not drawn; an empty legend has nothing to press.
    advance_ms(400);
    legend_frame(song, 1); // only Back is drawn (883..953)
    advance_ms(16);
    tap(840.f, 522.f);
    legend_frame(song, 1);
    pad = pad_frame();
    advance_ms(16);
    legend_frame(song, 0);
    advance_ms(16);
    tap(918.f, 522.f);
    legend_frame(song, 0);
    pad2 = pad_frame();
    snprintf(why, sizeof(why), "hidden entry 0x%x, empty legend 0x%x", pad, pad2);
    check("legend: only entries drawn in the current frame can be pressed", pad == 0 && pad2 == 0, why);

    // Other legends: costume menu (touch pad, Triangle, Back), config (OPTIONS), social (L1/R1 pair),
    // viewer (sticks: no button).
    static const TestLegendEntry costume[] = {{7, 3, 70.f}, {6, 25, 100.f}, {17, 30, 110.f}};
    static const TestLegendEntry config[] = {{7, 3, 70.f}, {18, 15, 140.f}, {9, 2, 60.f}};
    static const TestLegendEntry social[] = {{7, 3, 70.f}, {19, 41, 160.f}, {1, 1, 100.f}};
    static const TestLegendEntry viewer[] = {{7, 3, 70.f}, {13, 9, 100.f}, {12, 4, 100.f}, {11, 8, 80.f}, {10, 7, 80.f}};
    static const struct {
        const char *name;
        const TestLegendEntry *legend;
        int n;
        float x;
        uint32_t want;
    } cases[] = {
        {"Triangle", costume, 3, 830.f, 0x40},     {"touch pad", costume, 3, 730.f, 0x8000},
        {"OPTIONS", config, 3, 800.f, 0x4000},     {"Cross", config, 3, 720.f, 0x80},
        {"L1 of L1/R1", social, 3, 730.f, 0x100},  {"R1 of L1/R1", social, 3, 870.f, 0x200},
        {"Up of up/down", social, 3, 640.f, 0x4},  {"Down of up/down", social, 3, 700.f, 0x8},
        {"R1", viewer, 5, 650.f, 0x200},           {"L1", viewer, 5, 560.f, 0x100},
        {"stick entry (no button)", viewer, 5, 830.f, 0},
    };
    int ok = 1;
    why[0] = '\0';
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        advance_ms(16);
        legend_frame(cases[i].legend, cases[i].n);
        advance_ms(16);
        tap(cases[i].x, 525.f);
        legend_frame(cases[i].legend, cases[i].n);
        pad = pad_frame();
        if (pad != cases[i].want) {
            snprintf(why, sizeof(why), "%s: pad 0x%x, expected 0x%x", cases[i].name, pad, cases[i].want);
            ok = 0;
        }
    }
    check("legend: Triangle, touch pad, OPTIONS, Cross, L1/R1 and up/down halves, L1, R1; a stick entry presses nothing",
          ok, why);

    // A press on a legend entry is the legend's alone: the result screen (a click anywhere continues with
    // Cross) and a list under the pointer do not act on it.
    static const TestLegendEntry back[] = {{7, 3, 70.f}};
    uint64_t moved;
    list_setup(0x123456, 10, 6, 0);
    advance_ms(400);
    ps4_hook_p3d_result_update(&g_ctx);
    legend_frame(back, 1);
    advance_ms(16);
    tap(918.f, 522.f);
    ps4_hook_p3d_result_update(&g_ctx);
    legend_frame(back, 1);
    pad = frame(0, 0, &moved);
    ps4_hook_p3d_result_update(&g_ctx);
    legend_frame(back, 1);
    pad2 = frame(0, 0, &moved);
    snprintf(why, sizeof(why), "pad=0x%x then 0x%x", pad, pad2);
    check("legend over the result screen: a tap on Back presses Circle only (no Cross from the screen)",
          pad == 0x10 && pad2 == 0, why);
    tap(500.f, 522.f); // beside the entry, in the legend's band
    ps4_hook_p3d_result_update(&g_ctx);
    legend_frame(back, 1);
    pad = frame(0, 0, &moved);
    snprintf(why, sizeof(why), "pad=0x%x", pad);
    check("legend over the result screen: a tap beside the entries still continues the screen", pad == 0x80, why);
    // The legend was last drawn long ago (another screen): its old entries claim nothing.
    advance_ms(400);
    ps4_hook_p3d_result_update(&g_ctx);
    advance_ms(16);
    tap(918.f, 522.f);
    ps4_hook_p3d_result_update(&g_ctx);
    pad = frame(0, 0, &moved);
    snprintf(why, sizeof(why), "pad=0x%x", pad);
    check("legend not drawn any more: a tap where an entry was belongs to the screen again", pad == 0x80, why);

    // [input] mouse = false: the legend is still read, nothing is pressed.
    g_config.effective.game_mouse = 0;
    work_setup();
    advance_ms(400);
    legend_frame(song, 3);
    advance_ms(16);
    tap(918.f, 522.f);
    legend_frame(song, 3);
    pad = pad_frame();
    snprintf(why, sizeof(why), "pad=0x%x", pad);
    check("legend: mouse off in config.toml presses nothing", pad == 0, why);
    g_config.effective.game_mouse = 1;

    // Unexpected guest state: one ERROR, the legend's mouse is off from then on, guest memory untouched.
    static uint8_t before[GUEST_SIZE];
    static const TestLegendEntry bad[] = {{7, 3, 70.f}, {0x30, 1, 50.f}};
    work_setup();
    advance_ms(400);
    legend_frame(song, 3);
    advance_ms(16);
    tap(918.f, 522.f);
    legend_frame(bad, 2); // writes the entries, then draws them
    memcpy(before, g_guest, GUEST_SIZE);
    const GuestContext ctx_before = g_ctx;
    advance_ms(16);
    tap(918.f, 522.f);
    legend_frame(bad, 2);
    pad = pad_frame();
    const int untouched = !memcmp(before, g_guest, GUEST_SIZE) && ctx_before.rax == g_ctx.rax;
    advance_ms(16);
    tap(918.f, 522.f);
    legend_frame(song, 3);
    pad2 = pad_frame();
    snprintf(why, sizeof(why), "pad=0x%x then 0x%x untouched=%d", pad, pad2, untouched);
    check("legend: an unknown button id disables the legend's mouse (nothing pressed, guest memory untouched)",
          pad == 0 && pad2 == 0 && untouched, why);
}

/* --- touch: the gesture state machine, touch script steps and the menus under a finger --- */
// A finger at a layout point of a 1280x720 view.
static void finger(int phase, float lx, float ly) {
    float nx, ny;
    ps4_game_mouse_unmap(lx, ly, 1280.f, 720.f, &nx, &ny);
    ps4_game_mouse_host_touch(phase, nx, ny, 1280.f, 720.f);
}
// The finger moves from (x, y0) to (x, y1) in `steps` moves 16 ms apart (it is already down).
static void finger_line(float x, float y0, float y1, int steps) {
    for (int i = 1; i <= steps; i++) {
        advance_ms(16);
        finger(PS4_GAME_TOUCH_MOVED, x, y0 + (y1 - y0) * (float)i / (float)steps);
    }
}

static void gesture_checks(void) {
    Ps4GameMouseSite site = PS4_GAME_MOUSE_SITE("gesture site");
    Ps4GameMouseFrame f;
    char why[240];
    ps4_game_mouse_reset_for_test();
    g_config.effective.game_mouse = 1;
    ps4_game_mouse_poll(&site, &f);
    // A tap.
    finger(PS4_GAME_TOUCH_BEGAN, 300.f, 200.f);
    advance_ms(16);
    ps4_game_mouse_poll(&site, &f);
    snprintf(why, sizeof(why), "touch=%d began=%d down=(%g,%g) pressed=%d inside=%d moved=%d left_down=%d", f.touch,
             f.touch_began, f.down_x, f.down_y, f.pressed, f.inside, f.moved, f.left_down);
    check("touch: a finger going down is no press and no hover, but is reported as down",
          f.touch && f.touch_began && near(f.down_x, 300.f) && near(f.down_y, 200.f) && !f.pressed && !f.inside &&
              !f.moved && f.left_down && !f.drag,
          why);
    advance_ms(60);
    finger(PS4_GAME_TOUCH_ENDED, 300.f, 200.f);
    ps4_game_mouse_poll(&site, &f);
    snprintf(why, sizeof(why), "pressed=%d at (%g,%g) began=%d left_down=%d", f.pressed, f.press_x, f.press_y,
             f.touch_began, f.left_down);
    check("touch: lifting without movement is a tap at the point it went down",
          f.pressed && near(f.press_x, 300.f) && near(f.press_y, 200.f) && !f.touch_began && !f.left_down, why);
    ps4_game_mouse_poll(&site, &f);
    check("touch: one tap is one press", !f.pressed, "");
    // Movement inside the slop is still a tap.
    finger(PS4_GAME_TOUCH_BEGAN, 300.f, 200.f);
    advance_ms(16);
    finger(PS4_GAME_TOUCH_MOVED, 306.f, 207.f); // 9.2 units
    advance_ms(16);
    ps4_game_mouse_poll(&site, &f);
    const int drag_in_slop = f.drag;
    finger(PS4_GAME_TOUCH_ENDED, 306.f, 207.f);
    ps4_game_mouse_poll(&site, &f);
    snprintf(why, sizeof(why), "drag=%d pressed=%d at (%g,%g)", drag_in_slop, f.pressed, f.press_x, f.press_y);
    check("touch: movement within the slop (10 units) stays a tap", !drag_in_slop && f.pressed && near(f.press_x, 300.f),
          why);
    // A slow vertical drag: no tap, movement from the slop crossing on, no coasting after a rest.
    finger(PS4_GAME_TOUCH_BEGAN, 600.f, 400.f);
    advance_ms(16);
    finger(PS4_GAME_TOUCH_MOVED, 602.f, 388.f); // 12.2 units: leaves the slop here
    ps4_game_mouse_poll(&site, &f);
    snprintf(why, sizeof(why), "drag=%d axis=%d from (%g,%g) dy=%g", f.drag, f.drag_axis, f.drag_x0, f.drag_y0, f.drag_dy);
    check("touch: moving past the slop starts a vertical drag at the touch point, without a jump",
          f.drag == 1 && f.drag_axis == PS4_GAME_DRAG_VERTICAL && near(f.drag_x0, 600.f) && near(f.drag_y0, 400.f) &&
              near(f.drag_dy, 0.f),
          why);
    finger_line(602.f, 388.f, 288.f, 10);
    ps4_game_mouse_poll(&site, &f);
    snprintf(why, sizeof(why), "drag=%d dy=%g dx=%g", f.drag, f.drag_dy, f.drag_dx);
    check("touch: the drag reports the finger's movement since the last poll", f.drag == 1 && near(f.drag_dy, -100.f) &&
                                                                                   near(f.drag_dx, 0.f),
          why);
    ps4_game_mouse_poll(&site, &f);
    check("touch: a resting finger reports no movement", f.drag == 1 && near(f.drag_dy, 0.f), "");
    advance_ms(200); // the finger rests, then lifts
    finger(PS4_GAME_TOUCH_ENDED, 602.f, 288.f);
    ps4_game_mouse_poll(&site, &f);
    snprintf(why, sizeof(why), "drag=%d pressed=%d dy=%g", f.drag, f.pressed, f.drag_dy);
    check("touch: a drag that rests before lifting ends there: no tap, no coasting", !f.drag && !f.pressed &&
                                                                                         near(f.drag_dy, 0.f),
          why);
    // A flick: 1500 units/s upwards, lifted while moving.
    finger(PS4_GAME_TOUCH_BEGAN, 600.f, 400.f);
    finger_line(600.f, 400.f, 280.f, 5); // 24 units per 16 ms = 1500 units/s
    ps4_game_mouse_poll(&site, &f);
    finger(PS4_GAME_TOUCH_ENDED, 600.f, 280.f);
    ps4_game_mouse_poll(&site, &f);
    snprintf(why, sizeof(why), "drag=%d pressed=%d", f.drag, f.pressed);
    check("touch: a finger lifted while moving leaves the list coasting", f.drag == 2 && !f.pressed, why);
    float half = 0.f, total = 0.f;
    for (int ms = 2; ms <= 5000; ms += 2) { // polled like a running screen (a site not polled for 250 ms is fresh)
        advance_ms(2);
        ps4_game_mouse_poll(&site, &f);
        total += f.drag_dy;
        if (ms == 346) half = total; // tau * ln 2: half of the speed is left
    }
    snprintf(why, sizeof(why), "half=%g total=%g drag=%d", half, total, f.drag);
    // v0 * tau = 1500 * 0.4995 = 749 units if it ran out completely; it stops at 20 units/s: 739.
    check("touch: coasting decays like UIScrollView (about v0 * 0.5 s in total, half the speed after 346 ms) and stops",
          fabsf(total + 739.f) < 6.f && fabsf(half + 374.5f) < 6.f && f.drag == 0, why);
    // A new touch stops the coasting.
    finger(PS4_GAME_TOUCH_BEGAN, 600.f, 400.f);
    finger_line(600.f, 400.f, 280.f, 5);
    finger(PS4_GAME_TOUCH_ENDED, 600.f, 280.f);
    advance_ms(50);
    ps4_game_mouse_poll(&site, &f);
    const int coasting = f.drag;
    finger(PS4_GAME_TOUCH_BEGAN, 100.f, 100.f);
    ps4_game_mouse_poll(&site, &f);
    advance_ms(100);
    Ps4GameMouseFrame g;
    ps4_game_mouse_poll(&site, &g);
    snprintf(why, sizeof(why), "coasting=%d then drag=%d dy=%g", coasting, g.drag, g.drag_dy);
    check("touch: a new touch stops the coasting", coasting == 2 && !f.drag && !g.drag && near(g.drag_dy, 0.f), why);
    finger(PS4_GAME_TOUCH_CANCELLED, 100.f, 100.f);
    ps4_game_mouse_poll(&site, &f);
    check("touch: a cancelled touch is no tap", !f.pressed && !f.left_down, "");
    // Horizontal: axis lock and swipes.
    finger(PS4_GAME_TOUCH_BEGAN, 700.f, 300.f);
    advance_ms(16);
    finger(PS4_GAME_TOUCH_MOVED, 680.f, 304.f);
    advance_ms(16);
    finger(PS4_GAME_TOUCH_MOVED, 600.f, 350.f); // the axis stays horizontal
    ps4_game_mouse_poll(&site, &f);
    const int axis = f.drag_axis;
    advance_ms(16);
    finger(PS4_GAME_TOUCH_ENDED, 600.f, 350.f);
    ps4_game_mouse_poll(&site, &f);
    snprintf(why, sizeof(why), "axis=%d swipe=%d drag=%d pressed=%d", axis, f.swipe, f.drag, f.pressed);
    check("touch: a horizontal drag of 100 units to the left is a swipe left, without coasting or a tap",
          axis == PS4_GAME_DRAG_HORIZONTAL && f.swipe == -1 && !f.drag && !f.pressed, why);
    ps4_game_mouse_poll(&site, &f);
    check("touch: one swipe is reported once", f.swipe == 0, "");
    finger(PS4_GAME_TOUCH_BEGAN, 700.f, 300.f);
    advance_ms(16);
    finger(PS4_GAME_TOUCH_MOVED, 740.f, 300.f);
    advance_ms(16);
    finger(PS4_GAME_TOUCH_ENDED, 740.f, 300.f);
    ps4_game_mouse_poll(&site, &f);
    check("touch: a horizontal drag shorter than 60 units is neither a swipe nor a tap", f.swipe == 0 && !f.pressed, "");
    finger(PS4_GAME_TOUCH_BEGAN, 700.f, 300.f);
    advance_ms(16);
    finger(PS4_GAME_TOUCH_ENDED, 790.f, 300.f); // the lift carries the last position
    ps4_game_mouse_poll(&site, &f);
    check("touch: the lift's position counts: a quick swipe right", f.swipe == 1 && !f.pressed, "");
    // A hook takes the finger: no tap, no drag.
    finger(PS4_GAME_TOUCH_BEGAN, 900.f, 520.f);
    ps4_game_mouse_touch_consume();
    advance_ms(16);
    finger(PS4_GAME_TOUCH_MOVED, 900.f, 400.f);
    ps4_game_mouse_poll(&site, &f);
    const int consumed_drag = f.drag, consumed_down = f.left_down;
    finger(PS4_GAME_TOUCH_ENDED, 900.f, 400.f);
    ps4_game_mouse_poll(&site, &f);
    snprintf(why, sizeof(why), "drag=%d down=%d pressed=%d", consumed_drag, consumed_down, f.pressed);
    check("touch: a finger a hook has taken neither drags nor taps, and is still reported down while it is",
          !consumed_drag && consumed_down && !f.pressed && !f.left_down, why);
    // Outside the image, stale sites, the switch, back to the mouse.
    ps4_game_mouse_host_touch(PS4_GAME_TOUCH_BEGAN, 0.05f, 0.5f, 2000.f, 720.f); // in the left bar
    ps4_game_mouse_host_touch(PS4_GAME_TOUCH_ENDED, 0.05f, 0.5f, 2000.f, 720.f);
    ps4_game_mouse_poll(&site, &f);
    check("touch: a finger in a letterbox bar is ignored", !f.pressed && !f.touch_began, "");
    finger(PS4_GAME_TOUCH_BEGAN, 600.f, 400.f);
    finger_line(600.f, 400.f, 200.f, 10);
    advance_ms(400); // the site was not polled: its screen was not active
    ps4_game_mouse_poll(&site, &f);
    snprintf(why, sizeof(why), "fresh=%d dy=%g began=%d", f.fresh, f.drag_dy, f.touch_began);
    check("touch: a site that was not polled starts fresh (no earlier drag movement, no earlier touch)",
          f.fresh && near(f.drag_dy, 0.f) && !f.touch_began, why);
    finger(PS4_GAME_TOUCH_ENDED, 600.f, 200.f);
    g_config.effective.game_mouse = 0;
    tap(10.f, 10.f); // (mouse events while off)
    finger(PS4_GAME_TOUCH_BEGAN, 300.f, 200.f);
    finger(PS4_GAME_TOUCH_ENDED, 300.f, 200.f);
    ps4_game_mouse_poll(&site, &f);
    check("touch: [input] mouse off: nothing is reported", !f.enabled && !f.pressed && !f.touch && !f.touch_began, "");
    g_config.effective.game_mouse = 1;
    ps4_game_mouse_poll(&site, &f);
    check("touch: taps made while it was off are not delivered later", !f.pressed, "");
    at(480.f, 270.f, 0);
    ps4_game_mouse_poll(&site, &f);
    snprintf(why, sizeof(why), "touch=%d inside=%d moved=%d", f.touch, f.inside, f.moved);
    check("touch: a mouse event makes the pointer a mouse again (hover works)", !f.touch && f.inside && f.moved, why);
    at(480.f, 270.f, PS4_GAME_MOUSE_LEFT);
    ps4_game_mouse_poll(&site, &f);
    check("mouse: a press is still taken on the button-down edge", f.pressed && near(f.press_x, 480.f), "");
    at(480.f, 270.f, 0);
}

static void touch_script_checks(void) {
    Ps4GameMouseSite site = PS4_GAME_MOUSE_SITE("touch script site");
    Ps4GameMouseStep st[8];
    Ps4GameMouseFrame f;
    char err[160], why[240];
    int n = ps4_game_mouse_script_parse("tap@1000:100,200,tdown@1100:5,6,tmove@1200:7,8.5,tup@1300,"
                                        "drag@2000:700,400:700,200.5:120",
                                        st, 8, err, sizeof(err));
    check("script: touch steps parse",
          n == 5 && st[0].kind == PS4_MOUSE_STEP_TAP && near(st[0].x, 100.f) && near(st[0].y, 200.f) &&
              st[1].kind == PS4_MOUSE_STEP_TDOWN && st[2].kind == PS4_MOUSE_STEP_TMOVE && near(st[2].y, 8.5f) &&
              st[3].kind == PS4_MOUSE_STEP_TUP && st[3].at_ms == 1300 && st[4].kind == PS4_MOUSE_STEP_DRAG &&
              st[4].at_ms == 2000 && near(st[4].x, 700.f) && near(st[4].y, 400.f) && near(st[4].x2, 700.f) &&
              near(st[4].y2, 200.5f) && st[4].duration_ms == 120,
          err);
    static const struct {
        const char *name, *text, *expect;
    } bad[] = {
        {"drag without an end", "drag@10:1,2", "expected :X0,Y0:X1,Y1:MS"},
        {"drag without a duration", "drag@10:1,2:3,4", "expected :X0,Y0:X1,Y1:MS"},
        {"drag of 0 ms", "drag@10:1,2:3,4:0", "drag duration"},
        {"drag ending outside the layout", "drag@10:1,2:3,540:50", "outside the 960x540"},
        {"tap without a position", "tap@10", "expected :X,Y"},
        {"tup with a position", "tup@10:1,2", "unexpected text"},
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        err[0] = '\0';
        n = ps4_game_mouse_script_parse(bad[i].text, st, 8, err, sizeof(err));
        snprintf(why, sizeof(why), "n=%d err='%s', expected '%s'", n, err, bad[i].expect);
        check(bad[i].name, n == -1 && strstr(err, bad[i].expect) != NULL, why);
    }
    // Replay: a tap, a slow drag (500 ms, then no coasting is expected only if it rested: it does not, so it
    // coasts at 200 units/s) and a flick.
    ps4_game_mouse_reset_for_test();
    g_config.effective.game_mouse = 1;
    setenv("PS4_MOUSE_SCRIPT", "tap@1000:100,200,drag@2000:700,400:700,300:500,drag@4000:700,400:700,200:100", 1);
    g_now_us = 990000;
    ps4_game_mouse_poll(&site, &f);
    g_now_us = 1000000;
    ps4_game_mouse_poll(&site, &f);
    const int down_press = f.pressed, began = f.touch_began;
    g_now_us = 1080000;
    ps4_game_mouse_poll(&site, &f);
    snprintf(why, sizeof(why), "at down: pressed=%d began=%d; at up: pressed=%d (%g,%g)", down_press, began, f.pressed,
             f.press_x, f.press_y);
    check("script: tap = finger down, then a press when it lifts 80 ms later",
          !down_press && began && f.pressed && near(f.press_x, 100.f) && near(f.press_y, 200.f) && f.touch, why);
    float sum = 0.f;
    int dragged = 0;
    for (g_now_us = 2000000; g_now_us <= 2496000; g_now_us += 16000) {
        ps4_game_mouse_poll(&site, &f);
        sum += f.drag_dy;
        dragged |= f.drag == 1;
    }
    snprintf(why, sizeof(why), "sum=%g dragged=%d", sum, dragged);
    // 100 units up in 500 ms; the first 12.8 (four moves of 3.2) are the slop.
    check("script: drag moves the finger every 16 ms (movement after the slop is reported)",
          dragged && sum < -80.f && sum > -92.f, why);
    g_now_us = 2500000;
    ps4_game_mouse_poll(&site, &f);
    snprintf(why, sizeof(why), "drag=%d pressed=%d", f.drag, f.pressed);
    check("script: the drag lifts at its speed (200 units/s): the list coasts, no tap", f.drag == 2 && !f.pressed, why);
    g_now_us = 3900000;
    ps4_game_mouse_poll(&site, &f);
    check("script: the slow drag's coasting has ended", f.drag == 0, "");
    sum = 0.f;
    for (g_now_us = 4000000; g_now_us <= 9000000; g_now_us += 16000) {
        ps4_game_mouse_poll(&site, &f);
        sum += f.drag_dy;
    }
    snprintf(why, sizeof(why), "sum=%g drag=%d", sum, f.drag);
    // 200 units in 100 ms = 2000 units/s: 168 under the finger after the slop (left with the first move of
    // 32) + (2000 - 20) * 0.4995 coasting.
    check("script: a flick (200 units in 100 ms) travels about 1157 units", fabsf(sum + 1157.f) < 15.f && f.drag == 0, why);
    unsetenv("PS4_MOUSE_SCRIPT");
}

static void finger_tap(float x, float y) {
    finger(PS4_GAME_TOUCH_BEGAN, x, y);
    advance_ms(48);
    finger(PS4_GAME_TOUCH_ENDED, x, y);
}
#define SONG_Y(r) (113.f + 78.f * (float)(r) + 30.f)

static void touch_list_checks(void) {
    uint64_t moved;
    uint32_t pad;
    char why[240];
    // The port: scroll without moving the cursor off its item.
    list_setup(SONG_CALLER, 5, 25, 2);
    P3dListState ls;
    const char *bad = NULL;
    p3d_list_read(&g_ctx, kList + 0x10, &ls, &bad);
    int d = p3d_list_scroll(&g_ctx, &ls, 2, 0);
    snprintf(why, sizeof(why), "d=%d top=%u row=%u", d, rd32(TOP), rd32(ROW));
    check("list scroll: two rows down, the cursor stays on its item (row 2 -> 0)", d == 2 && rd32(TOP) == 2 &&
                                                                                     rd32(ROW) == 0,
          why);
    d = p3d_list_scroll(&g_ctx, &ls, 3, 0);
    snprintf(why, sizeof(why), "d=%d top=%u row=%u", d, rd32(TOP), rd32(ROW));
    check("list scroll: further down the top edge pushes the cursor to the next items", d == 3 && rd32(TOP) == 5 &&
                                                                                          rd32(ROW) == 0,
          why);
    d = p3d_list_scroll(&g_ctx, &ls, 100, 0);
    snprintf(why, sizeof(why), "d=%d top=%u row=%u", d, rd32(TOP), rd32(ROW));
    check("list scroll: stops with the last item on the last row", d == 15 && rd32(TOP) == 20 && rd32(ROW) == 0, why);
    d = p3d_list_scroll(&g_ctx, &ls, -3, 0);
    const int row_after_up = (int)rd32(ROW);
    d += p3d_list_scroll(&g_ctx, &ls, -100, 0);
    snprintf(why, sizeof(why), "d=%d top=%u row=%u (after 3 up: row %d)", d, rd32(TOP), rd32(ROW), row_after_up);
    check("list scroll: back up: the row follows the item, then the bottom edge pushes the cursor",
          d == -20 && row_after_up == 3 && rd32(TOP) == 0 && rd32(ROW) == 4, why);
    list_setup(SONG_CALLER, 5, 3, 1);
    p3d_list_read(&g_ctx, kList + 0x10, &ls, &bad);
    check("list scroll: a list that fits does not scroll", p3d_list_scroll(&g_ctx, &ls, 2, 0) == 0 && rd32(ROW) == 1, "");
    list_setup(CONFIG_CALLER, 9, 27, 1);
    wr32(TOP, 3);
    p3d_list_read(&g_ctx, kList + 0x10, &ls, &bad);
    d = p3d_list_scroll(&g_ctx, &ls, -3, 1);
    snprintf(why, sizeof(why), "d=%d top=%u row=%u", d, rd32(TOP), rd32(ROW));
    check("list scroll: the cursor never gets before the first selectable item (OK of an option list)",
          d == -3 && rd32(TOP) == 0 && rd32(ROW) == 4, why);
    wr32(ROW, 8);
    wr32(TOP, 0);
    p3d_list_read(&g_ctx, kList + 0x10, &ls, &bad);
    p3d_list_scroll(&g_ctx, &ls, 18, 1);
    p3d_list_scroll(&g_ctx, &ls, -18, 1);
    check("list scroll: option list down and up again", rd32(TOP) == 0 && rd32(ROW) == 8, "");

    // The song list under a finger.
    ps4_game_mouse_reset_for_test();
    g_config.effective.game_mouse = 1;
    list_setup(SONG_CALLER, 5, 60, 1);
    wr32(TOP, 10); // cursor 11 on row 1
    advance_ms(400);
    frame(0, 0, &moved);
    finger(PS4_GAME_TOUCH_BEGAN, 600.f, SONG_Y(3));
    frame(0, 0, &moved);
    frame(0, 0, &moved);
    snprintf(why, sizeof(why), "moved=%llu row=%u top=%u", (unsigned long long)moved, rd32(ROW), rd32(TOP));
    check("touch list: a finger going down on another row selects nothing (no hover)", moved == 0 && rd32(ROW) == 1 &&
                                                                                         rd32(TOP) == 10,
          why);
    // Drag up by 12 (slop) + 78 * 2 + 20: two rows and a quarter.
    finger(PS4_GAME_TOUCH_MOVED, 600.f, SONG_Y(3) - 12.f);
    uint64_t any = 0;
    pad = 0;
    for (int i = 1; i <= 22; i++) {
        advance_ms(0);
        finger(PS4_GAME_TOUCH_MOVED, 600.f, SONG_Y(3) - 12.f - 8.f * (float)i);
        pad |= frame(0, 0, &moved);
        any |= moved;
    }
    snprintf(why, sizeof(why), "top=%u row=%u any=%llu pad=0x%x", rd32(TOP), rd32(ROW), (unsigned long long)any, pad);
    check("touch list: dragging up by 176 units scrolls two rows (78 each), silently, the cursor stays on its item "
          "until the top edge pushes it",
          rd32(TOP) == 12 && rd32(ROW) == 0 && any == 0 && pad == 0, why);
    finger(PS4_GAME_TOUCH_MOVED, 600.f, SONG_Y(3) - 12.f - 176.f - 24.f); // 200: past the half of row 3
    frame(0, 0, &moved);
    snprintf(why, sizeof(why), "top=%u row=%u moved=%llu", rd32(TOP), rd32(ROW), (unsigned long long)moved);
    check("touch list: the list steps when the finger is half a row further", rd32(TOP) == 13 && rd32(ROW) == 0 &&
                                                                               moved == 0,
          why);
    // The finger rests: after 20 polls the new cursor is reported once.
    any = 0;
    int reports = 0;
    for (int i = 0; i < 40; i++) {
        frame(0, 0, &moved);
        if (moved) reports++;
        any |= moved;
    }
    snprintf(why, sizeof(why), "reports=%d code=%llu", reports, (unsigned long long)any);
    check("touch list: when the finger rests the new cursor is reported once as a move to a later item", reports == 1 &&
                                                                                                         any == 1,
          why);
    // Drag back down by three rows and lift after a rest: reported at the end as a move to an earlier item.
    for (int i = 1; i <= 23; i++) {
        finger(PS4_GAME_TOUCH_MOVED, 600.f, SONG_Y(3) - 212.f + 10.f * (float)i);
        frame(0, 0, &moved);
        any = moved ? 99 : any;
    }
    snprintf(why, sizeof(why), "top=%u row=%u", rd32(TOP), rd32(ROW));
    check("touch list: dragging down by 230 units scrolls three rows back; the cursor rides down with its item",
          rd32(TOP) == 10 && rd32(ROW) == 3 && any == 1, why);
    for (int i = 0; i < 19; i++) frame(0, 0, &moved); // the finger rests 300 ms
    finger(PS4_GAME_TOUCH_ENDED, 600.f, SONG_Y(3) + 18.f);
    pad = frame(0, 0, &moved);
    snprintf(why, sizeof(why), "moved=%llu pad=0x%x", (unsigned long long)moved, pad);
    check("touch list: lifting after a drag confirms nothing; the cursor did not change since the report: no move",
          moved == 0 && pad == 0 && frame(0, 0, &moved) == 0, why);
    // A flick up: 24 units per 16 ms, lifted one frame after the last move: 120 units in 96 ms = 1250 units/s
    // -> 96 under the finger after the slop + (1250 - 20) * 0.4995 = 614 coasting = 9.1 rows.
    wr32(TOP, 10);
    wr32(ROW, 1);
    finger(PS4_GAME_TOUCH_BEGAN, 600.f, SONG_Y(4));
    frame(0, 0, &moved);
    for (int i = 1; i <= 5; i++) {
        finger(PS4_GAME_TOUCH_MOVED, 600.f, SONG_Y(4) - 24.f * (float)i);
        frame(0, 0, &moved);
    }
    finger(PS4_GAME_TOUCH_ENDED, 600.f, SONG_Y(4) - 120.f);
    const uint32_t top_at_lift = rd32(TOP);
    reports = 0;
    uint32_t top_300ms = 0;
    for (int i = 0; i < 400; i++) {
        pad = frame(0, 0, &moved);
        if (moved) reports++, any = moved;
        if (i == 18) top_300ms = rd32(TOP);
        if (pad) reports += 100;
    }
    snprintf(why, sizeof(why), "top at lift %u, after 300 ms %u, at rest %u row=%u reports=%d code=%llu", top_at_lift,
             top_300ms, rd32(TOP), rd32(ROW), reports, (unsigned long long)any);
    check("touch list: a flick coasts on (fast first, then slower) for 9 rows in all and reports the cursor once at "
          "the end",
          top_at_lift == 11 && top_300ms >= 14 && top_300ms <= 16 && rd32(TOP) == 19 &&
              rd32(ROW) == 0 && reports == 1 && any == 1,
          why);
    // A hard flick towards the end of the list stops there and ends the coasting.
    wr32(TOP, 40);
    finger(PS4_GAME_TOUCH_BEGAN, 600.f, SONG_Y(4));
    frame(0, 0, &moved);
    for (int i = 1; i <= 4; i++) {
        finger(PS4_GAME_TOUCH_MOVED, 600.f, SONG_Y(4) - 80.f * (float)i);
        frame(0, 0, &moved);
    }
    finger(PS4_GAME_TOUCH_ENDED, 600.f, SONG_Y(4) - 320.f);
    int frames_to_rest = 0;
    Ps4GameMouseSite probe = PS4_GAME_MOUSE_SITE("probe");
    Ps4GameMouseFrame pf;
    for (int i = 0; i < 400; i++) {
        frame(0, 0, &moved);
        ps4_game_mouse_poll(&probe, &pf);
        if (pf.drag) frames_to_rest = i + 1;
    }
    snprintf(why, sizeof(why), "top=%u row=%u coasting for %d frames", rd32(TOP), rd32(ROW), frames_to_rest);
    check("touch list: a hard flick stops at the last item and the coasting ends there", rd32(TOP) == 55 &&
                                                                                           frames_to_rest < 120,
          why);
    // Taps: an unselected row is selected, the selected row is confirmed.
    wr32(TOP, 10);
    wr32(ROW, 1);
    advance_ms(400);
    frame(0, 0, &moved);
    finger_tap(600.f, SONG_Y(3));
    pad = frame(0, 0, &moved);
    const uint64_t moved_tap = moved;
    pad |= frame(0, 0, &moved);
    pad |= frame(0, 0, &moved);
    snprintf(why, sizeof(why), "moved=%llu row=%u top=%u pad=0x%x", (unsigned long long)moved_tap, rd32(ROW), rd32(TOP), pad);
    check("touch list: a tap on an unselected song selects it (the game's move) and does not confirm",
          moved_tap == 1 && rd32(ROW) == 3 && rd32(TOP) == 10 && pad == 0, why);
    finger_tap(600.f, SONG_Y(3));
    frame(0, 0, &moved);
    pad = frame(0, 0, &moved);
    snprintf(why, sizeof(why), "row=%u pad=0x%x", rd32(ROW), pad);
    check("touch list: a tap on the selected song confirms it (Cross for one pad update)", rd32(ROW) == 3 && pad == 0x80 &&
                                                                                           frame(0, 0, &moved) == 0,
          why);
    // The mouse keeps its behaviour on the same list: a click on an unselected row confirms it at once.
    at(600.f, SONG_Y(0), PS4_GAME_MOUSE_LEFT);
    at(600.f, SONG_Y(0), 0);
    frame(0, 0, &moved);
    pad = frame(0, 0, &moved);
    snprintf(why, sizeof(why), "row=%u pad=0x%x", rd32(ROW), pad);
    check("touch list: a mouse click on an unselected song still selects and confirms", rd32(ROW) == 0 && pad == 0x80, why);
    // Swipes: difficulty.
    finger(PS4_GAME_TOUCH_BEGAN, 700.f, 300.f);
    finger(PS4_GAME_TOUCH_MOVED, 650.f, 300.f);
    finger(PS4_GAME_TOUCH_ENDED, 600.f, 300.f);
    frame(0, 0, &moved);
    pad = frame(0, 0, &moved);
    const uint32_t row_swipe = rd32(ROW), top_swipe = rd32(TOP);
    finger(PS4_GAME_TOUCH_BEGAN, 600.f, 300.f);
    finger(PS4_GAME_TOUCH_ENDED, 700.f, 300.f);
    frame(0, 0, &moved);
    const uint32_t pad_right = frame(0, 0, &moved);
    snprintf(why, sizeof(why), "left swipe 0x%x, right swipe 0x%x, row=%u top=%u", pad, pad_right, row_swipe, top_swipe);
    check("touch list: swiping left on the song list presses Right (next difficulty), swiping right Left",
          pad == 0x1 && pad_right == 0x2 && row_swipe == 0 && top_swipe == 10, why);
    // A drag that starts beside the list does nothing.
    finger(PS4_GAME_TOUCH_BEGAN, 200.f, 400.f);
    for (int i = 1; i <= 20; i++) {
        finger(PS4_GAME_TOUCH_MOVED, 200.f, 400.f - 10.f * (float)i);
        frame(0, 0, &moved);
    }
    finger(PS4_GAME_TOUCH_ENDED, 200.f, 200.f);
    for (int i = 0; i < 100; i++) pad |= frame(0, 0, &moved);
    check("touch list: a drag that starts beside the list does not scroll it", rd32(TOP) == 10 && rd32(ROW) == 0, "");
    // Mouse off: a drag and a tap change nothing.
    g_config.effective.game_mouse = 0;
    finger(PS4_GAME_TOUCH_BEGAN, 600.f, SONG_Y(4));
    for (int i = 1; i <= 20; i++) {
        finger(PS4_GAME_TOUCH_MOVED, 600.f, SONG_Y(4) - 10.f * (float)i);
        frame(0, 0, &moved);
    }
    finger(PS4_GAME_TOUCH_ENDED, 600.f, SONG_Y(4) - 200.f);
    finger_tap(600.f, SONG_Y(4));
    pad = frame(0, 0, &moved);
    pad |= frame(0, 0, &moved);
    check("touch list: [input] mouse off: drags and taps change nothing", rd32(TOP) == 10 && rd32(ROW) == 0 && pad == 0 &&
                                                                          moved == 0,
          "");
    g_config.effective.game_mouse = 1;

    // The SYSTEM submenu (two rows 108 high from y = 166, no preview): a tap selects and confirms at once; a
    // drag over it does nothing.
    ps4_game_mouse_reset_for_test();
    list_setup(0x153e73ull, 2, 2, 0);
    advance_ms(400);
    frame(0, 0, &moved);
    finger(PS4_GAME_TOUCH_BEGAN, 200.f, 166.f + 108.f + 90.f);
    for (int i = 1; i <= 8; i++) {
        finger(PS4_GAME_TOUCH_MOVED, 200.f, 166.f + 108.f + 90.f - 10.f * (float)i);
        frame(0, 0, &moved);
    }
    advance_ms(120);
    finger(PS4_GAME_TOUCH_ENDED, 200.f, 166.f + 108.f + 10.f);
    pad = frame(0, 0, &moved);
    pad |= frame(0, 0, &moved);
    check("touch menu: a drag over a menu that does not scroll selects and confirms nothing", rd32(ROW) == 0 && pad == 0, "");
    finger_tap(200.f, 166.f + 108.f + 50.f);
    frame(0, 0, &moved);
    const uint64_t mm_moved = moved;
    pad = frame(0, 0, &moved);
    snprintf(why, sizeof(why), "moved=%llu row=%u pad=0x%x", (unsigned long long)mm_moved, rd32(ROW), pad);
    check("touch menu: a tap on a menu item selects and confirms it", mm_moved == 1 && rd32(ROW) == 1 && pad == 0x80, why);

    // Config menu: a finger scrolls the option rows; the cursor is reported when the scroll ends.
    ps4_game_mouse_reset_for_test();
    list_setup(CONFIG_CALLER, 9, 27, 2);
    advance_ms(400);
    frame(0, 0, &moved);
    finger(PS4_GAME_TOUCH_BEGAN, 300.f, cfg_y(6));
    frame(0, 0, &moved);
    finger(PS4_GAME_TOUCH_MOVED, 300.f, cfg_y(6) - 12.f);
    any = 0;
    for (int i = 1; i <= 20; i++) {
        finger(PS4_GAME_TOUCH_MOVED, 300.f, cfg_y(6) - 12.f - 36.45f * 0.25f * (float)i);
        frame(0, 0, &moved);
        any |= moved;
    }
    const uint32_t cfg_top = rd32(TOP), cfg_row = rd32(ROW);
    advance_ms(300);
    finger(PS4_GAME_TOUCH_ENDED, 300.f, cfg_y(6) - 12.f - 36.45f * 5.f);
    frame(0, 0, &moved);
    snprintf(why, sizeof(why), "top=%u row=%u during=%llu at end=%llu", cfg_top, cfg_row, (unsigned long long)any,
             (unsigned long long)moved);
    check("touch options: dragging five rows up scrolls the config rows; the pushed cursor is reported at the end",
          cfg_top == 5 && cfg_row == 0 && any == 0 && moved == 1, why);
}

// The song list's draw hooks: xmm1 = a row's y before 0x1b2b88; float [rbp - 0xbc] = the band's y before 0x1b2906.
static float song_row_y(float y) {
    g_ctx.xmm[1].f32[0] = y;
    ps4_hook_p3d_song_row_y(&g_ctx);
    return g_ctx.xmm[1].f32[0];
}
static float song_band_y(float eased) {
    float y;
    g_ctx.rbp = kStack;
    memcpy(g_guest + kStack - 0xbc, &eased, 4);
    ps4_hook_p3d_song_band_y(&g_ctx);
    memcpy(&y, g_guest + kStack - 0xbc, 4);
    return y;
}

static void touch_draw_checks(void) {
    uint64_t moved;
    char why[240];
    ps4_game_mouse_reset_for_test();
    g_config.effective.game_mouse = 1;
    list_setup(SONG_CALLER, 5, 60, 1);
    wr32(TOP, 10);
    advance_ms(400);
    frame(0, 0, &moved);
    check("song draw: without a scroll rows and band are drawn where the game puts them",
          near(song_row_y(124.f + 78.f), 202.f) && near(song_band_y(191.5f), 191.5f), "");
    finger(PS4_GAME_TOUCH_BEGAN, 600.f, SONG_Y(3));
    frame(0, 0, &moved);
    finger(PS4_GAME_TOUCH_MOVED, 600.f, SONG_Y(3) - 12.f);
    frame(0, 0, &moved);
    finger(PS4_GAME_TOUCH_MOVED, 600.f, SONG_Y(3) - 32.f); // 20 units after the slop: a quarter row
    frame(0, 0, &moved);
    float row2 = song_row_y(124.f + 78.f * 2), band = song_band_y(200.f);
    snprintf(why, sizeof(why), "row 2 at %g, band at %g, top=%u row=%u", row2, band, rd32(TOP), rd32(ROW));
    check("song draw: the finger moved 20 units up: rows and band are drawn 20 units higher, the list has not stepped",
          near(row2, 124.f + 156.f - 20.f) && near(band, 114.f + 78.f - 20.f) && rd32(TOP) == 10 && rd32(ROW) == 1, why);
    finger(PS4_GAME_TOUCH_MOVED, 600.f, SONG_Y(3) - 57.f); // 45 units: past the half row, the list steps
    frame(0, 0, &moved);
    row2 = song_row_y(124.f + 78.f * 2);
    band = song_band_y(200.f);
    snprintf(why, sizeof(why), "row 2 at %g, band at %g, top=%u row=%u", row2, band, rd32(TOP), rd32(ROW));
    // The item that was on row 3 is now row 2, drawn 33 below its place: where the finger has it (-45).
    check("song draw: when the list steps a row the rows are drawn the rest of the way below their new places "
          "(no jump on screen), the band stays on the cursor's item",
          near(row2, 124.f + 156.f + 33.f) && near(band, 114.f + 33.f) && rd32(TOP) == 11 && rd32(ROW) == 0, why);
    for (int i = 0; i < 19; i++) frame(0, 0, &moved); // the finger rests
    finger(PS4_GAME_TOUCH_ENDED, 600.f, SONG_Y(3) - 57.f);
    frame(0, 0, &moved);
    const float settle1 = song_row_y(124.f) - 124.f;
    frame(0, 0, &moved);
    const float settle2 = song_row_y(124.f) - 124.f;
    for (int i = 0; i < 10; i++) frame(0, 0, &moved);
    const float settled = song_row_y(124.f) - 124.f;
    snprintf(why, sizeof(why), "offsets %g, %g, then %g; band %g", settle1, settle2, settled, song_band_y(120.f));
    check("song draw: after the finger lifts the rows ease back onto whole rows and the hooks stop changing anything",
          settle1 < 33.f && settle1 > 0.f && settle2 < settle1 && near(settled, 0.f) && near(song_band_y(120.f), 120.f), why);
    // A scroll in progress, but the list's update stopped (another state of the screen draws the list).
    finger(PS4_GAME_TOUCH_BEGAN, 600.f, SONG_Y(3));
    frame(0, 0, &moved);
    finger(PS4_GAME_TOUCH_MOVED, 600.f, SONG_Y(3) - 12.f);
    frame(0, 0, &moved);
    finger(PS4_GAME_TOUCH_MOVED, 600.f, SONG_Y(3) - 32.f);
    frame(0, 0, &moved);
    const float during = song_row_y(124.f);
    advance_ms(200);
    snprintf(why, sizeof(why), "during %g, 200 ms after the last list update %g", during, song_row_y(124.f));
    check("song draw: the offset applies only while the list is updated", near(during, 104.f) && near(song_row_y(124.f), 124.f),
          why);
    frame(0, 0, &moved);
    g_config.effective.game_mouse = 0;
    frame(0, 0, &moved);
    check("song draw: [input] mouse off: rows are not moved", near(song_row_y(124.f), 124.f), "");
    g_config.effective.game_mouse = 1;
    finger(PS4_GAME_TOUCH_ENDED, 600.f, SONG_Y(3) - 32.f);
    // Unexpected guest values switch the draw offset off for good (the scroll itself keeps working).
    finger(PS4_GAME_TOUCH_BEGAN, 600.f, SONG_Y(3));
    frame(0, 0, &moved);
    finger(PS4_GAME_TOUCH_MOVED, 600.f, SONG_Y(3) - 12.f);
    frame(0, 0, &moved);
    finger(PS4_GAME_TOUCH_MOVED, 600.f, SONG_Y(3) - 32.f);
    frame(0, 0, &moved);
    const float bad = song_row_y(5000.f);
    snprintf(why, sizeof(why), "bad y -> %g, then a good row -> %g", bad, song_row_y(124.f));
    check("song draw: an unexpected row y disables the draw offset (value untouched, later rows untouched)",
          near(bad, 5000.f) && near(song_row_y(124.f), 124.f) && near(song_band_y(150.f), 150.f), why);
    finger(PS4_GAME_TOUCH_ENDED, 600.f, SONG_Y(3) - 32.f);
}

// The legend and the own-cursor menus under a finger.
static void touch_legend_checks(void) {
    char why[240];
    static const TestLegendEntry song[] = {{7, 3, 70.f}, {8, 12, 80.f}, {2, 13, 120.f}};
    ps4_game_mouse_reset_for_test();
    g_config.effective.game_mouse = 1;
    work_setup();
    advance_ms(400);
    legend_draw(song, 3);
    pad_frame();
    advance_ms(16);
    finger(PS4_GAME_TOUCH_BEGAN, 918.f, 522.f);
    legend_draw(song, 3);
    uint32_t pad = pad_frame();
    uint32_t held = 0;
    for (int i = 0; i < 10; i++) {
        advance_ms(16);
        legend_draw(song, 3);
        held = pad_frame();
    }
    finger(PS4_GAME_TOUCH_ENDED, 918.f, 522.f);
    advance_ms(16);
    legend_draw(song, 3);
    const uint32_t after = pad_frame();
    advance_ms(16);
    // The legend is gone (the button opened another screen): the lift must not become a tap there.
    uint32_t later = 0;
    for (int i = 0; i < 30; i++) {
        advance_ms(16);
        later |= pad_frame();
    }
    snprintf(why, sizeof(why), "at down 0x%x, held 0x%x, after the lift 0x%x, later 0x%x", pad, held, after, later);
    check("touch legend: a finger presses the entry's button when it goes down, holds it while it stays, and its lift "
          "is no tap for the next screen",
          pad == 0x10 && held == 0x10 && after == 0 && later == 0, why);
    // A tap elsewhere on a screen without a hook: Cross through the fallback, when the finger lifts.
    advance_ms(400);
    finger(PS4_GAME_TOUCH_BEGAN, 300.f, 300.f);
    advance_ms(16);
    pad = pad_frame();
    advance_ms(16);
    finger(PS4_GAME_TOUCH_ENDED, 300.f, 300.f);
    const uint32_t up = pad_frame();
    advance_ms(16);
    snprintf(why, sizeof(why), "down 0x%x up 0x%x", pad, up);
    check("touch fallback: a tap on a screen without a hook presses Cross when the finger lifts", pad == 0 && up == 0x80 &&
                                                                                                 pad_frame() == 0,
          why);
    finger(PS4_GAME_TOUCH_BEGAN, 300.f, 300.f);
    advance_ms(16);
    finger(PS4_GAME_TOUCH_MOVED, 300.f, 200.f);
    pad = pad_frame();
    advance_ms(16);
    finger(PS4_GAME_TOUCH_ENDED, 300.f, 200.f);
    pad |= pad_frame();
    check("touch fallback: a drag on a screen without a hook presses nothing", pad == 0, "");
    ps4_game_mouse_leave();
}

// The character list (cursor int16 at +0x20cc, count at +0x20e2; rows 40 apart from y = 150, x 142..458).
static uint32_t chara_frame(void) {
    const uint32_t pad = pad_frame();
    g_ctx.r12 = kWork;
    g_ctx.rax = 0;
    ps4_hook_p3d_ms_chara_up(&g_ctx);
    if (g_ctx.rax & 0xff) {
        wr16(kWork + 0x20cc, rd16(kWork + 0x20cc) - 1);
    } else {
        g_ctx.rax = 0;
        ps4_hook_p3d_ms_chara_down(&g_ctx);
        if (g_ctx.rax & 0xff) wr16(kWork + 0x20cc, rd16(kWork + 0x20cc) + 1);
    }
    advance_ms(16);
    return pad;
}
#define CHARA_CUR rd16(kWork + 0x20cc)
static void touch_step_checks(void) {
    char why[200];
    uint32_t pad = 0;
    ps4_game_mouse_reset_for_test();
    g_config.effective.game_mouse = 1;
    work_setup();
    wr16(kWork + 0x20e2, 6);
    advance_ms(400);
    chara_frame();
    finger(PS4_GAME_TOUCH_BEGAN, 300.f, 150.f + 40.f * 4 + 20.f);
    chara_frame();
    chara_frame();
    snprintf(why, sizeof(why), "cursor %d", CHARA_CUR);
    check("touch step menu: a finger going down moves nothing", CHARA_CUR == 0, why);
    advance_ms(32);
    finger(PS4_GAME_TOUCH_ENDED, 300.f, 150.f + 40.f * 4 + 20.f);
    for (int i = 0; i < 8; i++) pad |= chara_frame();
    snprintf(why, sizeof(why), "cursor %d pad=0x%x", CHARA_CUR, pad);
    check("touch step menu: a tap steps the game's cursor to the row and confirms it", CHARA_CUR == 4 && pad == 0x80, why);
    // Six entries are all visible: a drag does nothing.
    finger(PS4_GAME_TOUCH_BEGAN, 300.f, 400.f);
    pad = 0;
    for (int i = 1; i <= 10; i++) {
        finger(PS4_GAME_TOUCH_MOVED, 300.f, 400.f - 12.f * (float)i);
        pad |= chara_frame();
    }
    for (int i = 0; i < 8; i++) pad |= chara_frame();
    finger(PS4_GAME_TOUCH_ENDED, 300.f, 280.f);
    for (int i = 0; i < 8; i++) pad |= chara_frame();
    check("touch step menu: a drag over a list that shows all its entries does nothing", CHARA_CUR == 4 && pad == 0, "");
    // Twelve entries (the list scrolls; its first visible entry is not known): taps hit nothing, a drag moves
    // the cursor.
    wr16(kWork + 0x20e2, 12);
    wr16(kWork + 0x20cc, 2);
    pad = 0;
    finger_tap(300.f, 150.f + 40.f * 5 + 20.f);
    for (int i = 0; i < 8; i++) pad |= chara_frame();
    check("touch step menu: with more entries than measured rows a tap hits nothing", CHARA_CUR == 2 && pad == 0, "");
    finger(PS4_GAME_TOUCH_BEGAN, 300.f, 400.f);
    for (int i = 1; i <= 11; i++) { // 132 units up: 12 of slop + 120 = three entries of 40
        finger(PS4_GAME_TOUCH_MOVED, 300.f, 400.f - 12.f * (float)i);
        pad |= chara_frame();
    }
    for (int i = 0; i < 18; i++) pad |= chara_frame(); // the finger rests
    finger(PS4_GAME_TOUCH_ENDED, 300.f, 268.f);
    for (int i = 0; i < 8; i++) pad |= chara_frame();
    snprintf(why, sizeof(why), "cursor %d pad=0x%x", CHARA_CUR, pad);
    check("touch step menu: dragging a long character list up by three rows moves the cursor three entries on, "
          "through the game's own steps, and confirms nothing",
          CHARA_CUR == 5 && pad == 0, why);
}

/* --- the menus of the second pass: TUTORIAL, SOCIAL, COLLECTION, SYSTEM -> CROSS-SAVE, staff roll, markers --- */
// A second list container of the same screen, with its own caller.
static const uint64_t kList2 = 0x32000, kStack2 = 0x41000;
static uint64_t list2_frame(uint64_t caller, uint32_t list_result) {
    wr64(kStack2 + 8, caller);
    g_ctx.rbx = kList2;
    g_ctx.rbp = kStack2;
    g_ctx.rax = list_result;
    ps4_hook_p3d_list_update(&g_ctx);
    return g_ctx.rax;
}
static void click(float x, float y) {
    at(x, y, PS4_GAME_MOUSE_LEFT);
    at(x, y, 0);
}

static void menus2_checks(void) {
    uint64_t moved;
    uint32_t pad, pad2;
    char why[240];
    ps4_game_mouse_reset_for_test();
    g_config.effective.game_mouse = 1;
    advance_ms(1000);
    // TUTORIAL: 8 rows of 51 from y = 91.1; two tabs above (L1 / R1).
    list_setup(0x176579ull, 8, 13, 0);
    frame(0, 0, &moved);
    at(400.f, 91.1f + 51.f * 2 + 25.f, 0);
    frame(0, 0, &moved);
    snprintf(why, sizeof(why), "moved=%llu row=%u", (unsigned long long)moved, rd32(ROW));
    check("tutorial list: hover puts the cursor on the row", moved == 1 && rd32(ROW) == 2, why);
    click(600.f, 45.f);
    frame(0, 0, &moved);
    pad = frame(0, 0, &moved);
    pad2 = frame(0, 0, &moved);
    snprintf(why, sizeof(why), "pad 0x%x then 0x%x row=%u", pad, pad2, rd32(ROW));
    check("tutorial list: a click on the tab 'Game Help' presses R1 for one update and moves no cursor",
          pad == 0x200 && pad2 == 0 && rd32(ROW) == 2, why);
    click(300.f, 45.f);
    frame(0, 0, &moved);
    pad = frame(0, 0, &moved);
    check("tutorial list: a click on the tab 'Tutorial' presses L1", pad == 0x100, "");
    click(400.f, 91.1f + 51.f * 5 + 25.f);
    frame(0, 0, &moved);
    pad = frame(0, 0, &moved);
    snprintf(why, sizeof(why), "pad 0x%x row=%u", pad, rd32(ROW));
    check("tutorial list: a click on a row selects it and presses Cross", pad == 0x80 && rd32(ROW) == 5, why);
    click(400.f, 80.f); // between the tabs and the first row
    frame(0, 0, &moved);
    pad = frame(0, 0, &moved);
    check("tutorial list: a click between the tabs and the rows does nothing", pad == 0 && rd32(ROW) == 5, "");

    // SOCIAL: the character list alone, then also updated (not drawn) while the event list has the screen.
    advance_ms(400);
    list_setup(0x11f68eull, 8, 8, 0);
    frame(0, 0, &moved);
    at(250.f, 107.7f + 40.f * 3 + 20.f, 0);
    frame(0, 0, &moved);
    snprintf(why, sizeof(why), "moved=%llu row=%u", (unsigned long long)moved, rd32(ROW));
    check("social: hovering a character moves the character list's cursor", moved == 1 && rd32(ROW) == 3, why);
    make_list(kList2 + 0x10, 5, 8, 0, 0);
    uint64_t moved2 = list2_frame(0x11e632ull, 0); // the event list's update starts to run
    frame(0, 0, &moved);
    at(250.f, 107.7f + 40.f * 6 + 20.f, 0); // where character row 6 was: now the portrait
    frame(0, 0, &moved);
    moved2 = list2_frame(0x11e632ull, 0);
    snprintf(why, sizeof(why), "character list moved=%llu row=%u, event list moved=%llu", (unsigned long long)moved,
             rd32(ROW), (unsigned long long)moved2);
    check("social: while the event list is updated the character list (the hidden L1/R1 switcher) ignores the pointer",
          moved == 0 && rd32(ROW) == 3 && moved2 == 0, why);
    at(600.f, 44.8f + 89.9f * 2 + 40.f, 0); // event row 2
    frame(0, 0, &moved);
    moved2 = list2_frame(0x11e632ull, 0);
    snprintf(why, sizeof(why), "event list moved=%llu row=%u, character row=%u", (unsigned long long)moved2,
             rd32(kList2 + 0x10 + 0x54), rd32(ROW));
    check("social: hovering an event moves the event list's cursor only", moved2 == 1 && rd32(kList2 + 0x10 + 0x54) == 2 &&
                                                                              rd32(ROW) == 3, why);
    click(600.f, 44.8f + 89.9f * 1 + 40.f);
    pad = 0;
    for (int i = 0; i < 3; i++) {
        pad |= frame(0, 0, &moved);
        list2_frame(0x11e632ull, 0);
    }
    snprintf(why, sizeof(why), "pad 0x%x event row=%u", pad, rd32(kList2 + 0x10 + 0x54));
    check("social: a click on an event selects it and presses Cross (the game then asks to view it)",
          pad == 0x80 && rd32(kList2 + 0x10 + 0x54) == 1, why);

    // COLLECTION: menu, character list (4 rows of 95), viewer menu with its separator, viewer lists, score list.
    advance_ms(400);
    list_setup(0xde79bull, 10, 3, 0);
    frame(0, 0, &moved);
    click(200.f, 199.4f + 40.f * 2 + 20.f);
    frame(0, 0, &moved);
    pad = frame(0, 0, &moved);
    check("collection menu: a click on CREDIT selects it and presses Cross", pad == 0x80 && rd32(ROW) == 2, "");
    advance_ms(400);
    list_setup(0xdfd08ull, 4, 18, 0);
    frame(0, 0, &moved);
    at(750.f, 81.1f + 95.f * 3 + 40.f, 0);
    frame(0, 0, &moved);
    check("collection character list: hover on the fourth row", moved == 1 && rd32(ROW) == 3, "");
    advance_ms(400);
    list_setup(0xdcc48ull, 10, 10, 0);
    frame(0, 0, &moved);
    at(250.f, 51.f + 40.f * 8 + 20.f, 0); // the slot below the separator: Voice = item 7
    frame(0, 0, &moved);
    snprintf(why, sizeof(why), "moved=%llu row=%u", (unsigned long long)moved, rd32(ROW));
    check("character viewer menu: the row slot below the separator is item 7 (Voice)", moved == 1 && rd32(ROW) == 7, why);
    at(250.f, 51.f + 40.f * 7 + 20.f, 0); // the separator
    frame(0, 0, &moved);
    click(250.f, 51.f + 40.f * 7 + 20.f);
    frame(0, 0, &moved);
    pad = frame(0, 0, &moved);
    snprintf(why, sizeof(why), "moved=%llu row=%u pad=0x%x", (unsigned long long)moved, rd32(ROW), pad);
    check("character viewer menu: the separator slot selects and confirms nothing", moved == 0 && rd32(ROW) == 7 && pad == 0,
          why);
    at(250.f, 51.f + 40.f * 10 + 20.f, 0); // VR Mode = item 9 in slot 10
    frame(0, 0, &moved);
    at(250.f, 51.f + 40.f * 3 + 20.f, 0);
    frame(0, 0, &moved);
    check("character viewer menu: slots above the separator are their items; the last slot is item 9",
          rd32(ROW) == 3 && moved == 2, "");
    advance_ms(400);
    list_setup(0xdcd69ull, 8, 22, 2);
    frame(0, 0, &moved);
    finger_tap(250.f, 52.f + 40.f * 5 + 20.f);
    frame(0, 0, &moved);
    pad = frame(0, 0, &moved);
    finger_tap(250.f, 52.f + 40.f * 5 + 20.f);
    frame(0, 0, &moved);
    pad2 = frame(0, 0, &moved);
    snprintf(why, sizeof(why), "first tap pad 0x%x row=%u, second tap pad 0x%x", pad, rd32(ROW), pad2);
    check("viewer outfit list: a tap on another outfit only selects it (the model shows it), a second tap confirms",
          pad == 0 && rd32(ROW) == 5 && pad2 == 0x80, why);
    advance_ms(400);
    list_setup(0xdf506ull, 5, 61, 0);
    frame(0, 0, &moved);
    click(811.f, 91.f);
    frame(0, 0, &moved);
    pad = frame(0, 0, &moved);
    click(222.f, 91.f);
    frame(0, 0, &moved);
    pad2 = frame(0, 0, &moved);
    snprintf(why, sizeof(why), "0x%x, 0x%x", pad, pad2);
    check("score list: the drawn difficulty arrows press d-pad Right and Left", pad == 0x1 && pad2 == 0x2, why);
    at(500.f, 168.3f + 63.84f * 4 + 30.f, 0);
    frame(0, 0, &moved);
    check("score list: hover on the fifth row", moved == 1 && rd32(ROW) == 4, "");

    // Choice window with 3 entries (the staff roll's pause menu): one row lower than with 4 or 5.
    advance_ms(400);
    list_setup(0x167df7ull, 10, 3, 0);
    frame(0, 0, &moved);
    at(400.f, 211.4f + 40.f + 20.f, 0); // "End"
    frame(0, 0, &moved);
    snprintf(why, sizeof(why), "row=%u", rd32(ROW));
    check("choice window: with 3 entries the rows start one row lower (y = 211.4)", moved == 1 && rd32(ROW) == 1, why);
    advance_ms(400);
    list_setup(0x167df7ull, 10, 4, 0);
    frame(0, 0, &moved);
    at(410.f, 211.4f + 40.f + 20.f, 0);
    frame(0, 0, &moved);
    check("choice window: with 4 entries the same point is the third row (rows from y = 172)", rd32(ROW) == 2, "");

    // SYSTEM -> CROSS-SAVE: Save / Load (cursor byte at +0x150 of the main menu object in r12).
    advance_ms(400);
    const uint64_t mm = 0x70000;
    memset(g_guest + mm, 0, 0x188);
    memset(&g_ctx, 0, sizeof(g_ctx));
    g_ctx.mem_base = g_guest;
    g_ctx.mem_size = GUEST_SIZE;
    memset(g_guest + kPad0, 0, 0x200);
    g_ctx.r12 = mm;
    g_ctx.rax = 0x7700;
    ps4_hook_p3d_saveload_toggle(&g_ctx);
    advance_ms(16);
    at(260.f, 291.f, 0); // Load
    g_ctx.r12 = mm;
    g_ctx.rax = 0x7700;
    ps4_hook_p3d_saveload_toggle(&g_ctx);
    const uint64_t up1 = g_ctx.rax;
    g_guest[mm + 0x150] = 1; // the game flipped its cursor
    advance_ms(16);
    g_ctx.rax = 0x7700;
    ps4_hook_p3d_saveload_toggle(&g_ctx);
    const uint64_t up2 = g_ctx.rax;
    snprintf(why, sizeof(why), "al 0x%llx then 0x%llx", (unsigned long long)up1, (unsigned long long)up2);
    check("save / load: hovering Load while the cursor is on Save answers the game's Up test once (the game flips its "
          "cursor), then no more",
          up1 == 0x7701 && up2 == 0x7700, why);
    advance_ms(16);
    click(260.f, 251.f); // Save
    g_ctx.r12 = mm;
    g_ctx.rax = 0;
    ps4_hook_p3d_saveload_toggle(&g_ctx);
    const uint64_t up3 = g_ctx.rax;
    g_guest[mm + 0x150] = 0;
    pad = pad_frame();
    advance_ms(16);
    pad2 = pad_frame();
    snprintf(why, sizeof(why), "al %llu, pad 0x%x then 0x%x", (unsigned long long)up3, pad, pad2);
    check("save / load: a click on Save flips the cursor to it and presses Cross once", up3 == 1 && pad == 0x80 && pad2 == 0,
          why);
    advance_ms(16);
    click(700.f, 400.f); // beside the rows
    g_ctx.r12 = mm;
    g_ctx.rax = 0;
    ps4_hook_p3d_saveload_toggle(&g_ctx);
    pad = pad_frame();
    check("save / load: a click beside the two rows does nothing (the menu owns the pointer: no fallback Cross)",
          g_ctx.rax == 0 && pad == 0, "");
    static uint8_t before[0x188];
    g_guest[mm + 0x150] = 2; // not a cursor
    memcpy(before, g_guest + mm, sizeof(before));
    advance_ms(16);
    at(260.f, 291.f, 0);
    g_ctx.r12 = mm;
    g_ctx.rax = 0;
    ps4_hook_p3d_saveload_toggle(&g_ctx);
    check("save / load: an unexpected cursor value disables the menu's mouse; nothing is answered or written",
          g_ctx.rax == 0 && !memcmp(before, g_guest + mm, sizeof(before)), "");

    // GAME MODE menu (own cursor: int16 +0x2420, count int16 +0x2404; rows of 40 from y = 191.7).
    advance_ms(400);
    work_setup();
    wr16(kWork + 0x2404, 4);
    wr16(kWork + 0x2420, 0);
    pad = 0;
    for (int i = 0; i < 12; i++) {
        if (i == 2) click(300.f, 191.7f + 40.f * 3 + 20.f); // "Watch Replay"
        pad |= pad_frame();
        g_ctx.r12 = kWork;
        g_ctx.rax = 0;
        ps4_hook_p3d_ms_mode_up(&g_ctx);
        if (g_ctx.rax & 0xff) {
            wr16(kWork + 0x2420, rd16(kWork + 0x2420) - 1);
        } else {
            g_ctx.rax = 0;
            ps4_hook_p3d_ms_mode_down(&g_ctx);
            if (g_ctx.rax & 0xff) wr16(kWork + 0x2420, rd16(kWork + 0x2420) + 1);
        }
        advance_ms(16);
    }
    snprintf(why, sizeof(why), "cursor %d pad=0x%x", rd16(kWork + 0x2420), pad);
    check("game mode menu: a click on the fourth row steps the game's cursor there and presses Cross",
          rd16(kWork + 0x2420) == 3 && pad == 0x80, why);
    // A right click while the pointer rests on another row: no step is forced, so the Circle is not hidden.
    advance_ms(16);
    wr16(kWork + 0x2420, 3);
    at(301.f, 191.7f + 20.f, 0);              // row 0, three steps away
    at(301.f, 191.7f + 20.f, PS4_GAME_MOUSE_RIGHT);
    at(301.f, 191.7f + 20.f, 0);
    pad = 0;
    int forced = 0;
    for (int i = 0; i < 4; i++) {
        pad |= pad_frame();
        g_ctx.r12 = kWork;
        g_ctx.rax = 0;
        ps4_hook_p3d_ms_mode_up(&g_ctx);
        forced += (int)(g_ctx.rax & 0xff);
        g_ctx.rax = 0;
        ps4_hook_p3d_ms_mode_down(&g_ctx);
        forced += (int)(g_ctx.rax & 0xff);
        advance_ms(16);
    }
    snprintf(why, sizeof(why), "pad=0x%x forced steps=%d", pad, forced);
    check("own-cursor menu: a right click presses Circle and forces no cursor step in its frames (back wins over hover)",
          pad == 0x10 && forced == 0, why);
    wr16(kWork + 0x2404, 0); // not a count
    advance_ms(16);
    at(300.f, 191.7f + 20.f, 0);
    g_ctx.r12 = kWork;
    g_ctx.rax = 0;
    ps4_hook_p3d_ms_mode_up(&g_ctx);
    check("game mode menu: an unexpected item count disables the menu's mouse", g_ctx.rax == 0 && rd16(kWork + 0x2420) == 3,
          "");

    // Staff roll: a click answers its OPTIONS test (the roll's pause menu opens).
    advance_ms(400);
    g_ctx.rax = 0x1200;
    ps4_hook_p3d_staffroll_skip(&g_ctx);
    const uint64_t idle = g_ctx.rax;
    advance_ms(16);
    click(480.f, 300.f);
    g_ctx.rax = 0x1200;
    ps4_hook_p3d_staffroll_skip(&g_ctx);
    const uint64_t skip = g_ctx.rax;
    advance_ms(16);
    g_ctx.rax = 0x1200;
    ps4_hook_p3d_staffroll_skip(&g_ctx);
    snprintf(why, sizeof(why), "0x%llx, 0x%llx, 0x%llx", (unsigned long long)idle, (unsigned long long)skip,
             (unsigned long long)g_ctx.rax);
    check("staff roll: a click answers the OPTIONS test for one frame", idle == 0x1200 && skip == 0x1201 && g_ctx.rax == 0x1200,
          why);
    g_config.effective.game_mouse = 0;
    advance_ms(16);
    click(480.f, 300.f);
    g_ctx.rax = 0x1200;
    ps4_hook_p3d_staffroll_skip(&g_ctx);
    check("staff roll: [input] mouse off: nothing", g_ctx.rax == 0x1200, "");
    g_config.effective.game_mouse = 1;

    // The dance scene marker: from the loading screen on a click or tap is no Cross; a replay keeps it.
    advance_ms(1000);
    pad_frame();
    advance_ms(16);
    tap(480.f, 270.f);
    pad = pad_frame();
    advance_ms(16);
    ps4_hook_p3d_dance_scene(&g_ctx); // the scene's task starts to run (loading)
    pad_frame();
    advance_ms(16);
    tap(480.f, 270.f);
    ps4_hook_p3d_dance_scene(&g_ctx);
    pad2 = pad_frame();
    advance_ms(16);
    finger_tap(480.f, 270.f);
    ps4_hook_p3d_dance_scene(&g_ctx);
    uint32_t pad3 = pad_frame();
    advance_ms(16);
    snprintf(why, sizeof(why), "before 0x%x, loading: click 0x%x, tap 0x%x", pad, pad2, pad3);
    check("dance scene: before it a click is Cross; while its task runs (loading, no note input yet) a click and a tap "
          "press nothing",
          pad == 0x80 && pad2 == 0 && pad3 == 0, why);
    ps4_hook_p3d_dance_scene(&g_ctx);
    ps4_hook_p3d_replay_input(&g_ctx); // a replay is shown
    pad_frame();
    advance_ms(16);
    tap(480.f, 270.f);
    ps4_hook_p3d_dance_scene(&g_ctx);
    ps4_hook_p3d_replay_input(&g_ctx);
    pad = pad_frame();
    snprintf(why, sizeof(why), "0x%x", pad);
    check("dance scene: during a replay a click is Cross again (it ends the replay)", pad == 0x80, why);
    advance_ms(400); // the scene is gone
    pad_frame();
    advance_ms(16);
    tap(480.f, 270.f);
    pad = pad_frame();
    check("dance scene: 400 ms after its last frame the fallback is back", pad == 0x80, "");
    advance_ms(1000);
}

/* --- note buttons under fingers while a song is played --- */
static void play_finger(uintptr_t id, int phase, float lx, float ly) {
    float nx, ny;
    ps4_game_mouse_unmap(lx, ly, 1280.f, 720.f, &nx, &ny);
    ps4_game_touch_event(id, phase, nx, ny, 1280.f, 720.f);
}
// The same for a view of vw x vh (a point outside the image is given in layout units too: x < 0 is the left bar).
static void play_finger_in(uintptr_t id, int phase, float lx, float ly, float vw, float vh) {
    float nx, ny;
    ps4_game_mouse_unmap(lx, ly, vw, vh, &nx, &ny);
    ps4_game_touch_event(id, phase, nx, ny, vw, vh);
}
// One frame of a running song: the pad update, then the game's note input (its marker and its test of
// the "scratch with L1 / R1" option, which reads 0 here: the option is off).
static int g_scratch_option;
static uint32_t play_pad(void) {
    const uint32_t pad = pad_frame();
    ps4_hook_p3d_gameplay_input(&g_ctx);
    g_ctx.rax = 0xabcdef00;
    ps4_hook_p3d_scratch_option(&g_ctx);
    g_scratch_option = (int)(g_ctx.rax & 0xff);
    if ((g_ctx.rax & ~0xffull) != 0xabcdef00) g_scratch_option = -1;
    advance_ms(16);
    return pad;
}

// Fingers that stay down while the image moves under them (iPhone Duo folded or opened, a rotation): no jump.
static void finger_at(uintptr_t id, int phase, float vx, float vy, float vw, float vh) {
    ps4_game_touch_event(id, phase, vx / vw, vy / vh, vw, vh);
}
static void pointer_at(int phase, float vx, float vy, float vw, float vh) {
    ps4_game_mouse_host_touch(phase, vx / vw, vy / vh, vw, vh);
}
static void relayout_checks(void) {
    char why[200];
    Ps4GameTouchPoint t[PS4_GAME_TOUCH_MAX];
    ps4_game_mouse_reset_for_test();
    g_config.effective.game_mouse = 1;
    work_setup();
    advance_ms(1000);
    ps4_game_mouse_set_image_area(0.f, 0.f, 1.f, 1.f);
    play_pad();
    // iPhone Duo open and flat (951x669 pt): a thumb holds Circle.
    float nx, ny;
    ps4_game_mouse_unmap(896.f, 270.f, 951.f, 669.f, &nx, &ny);
    const float vx = nx * 951.f, vy = ny * 669.f;
    finger_at(1, PS4_GAME_TOUCH_BEGAN, vx, vy, 951.f, 669.f);
    uint32_t pad = play_pad();
    // Tabletop: the image goes above the fold. The thumb has not moved on the glass.
    ps4_game_mouse_set_image_area(0.f, 0.f, 1.f, 314.5f / 669.f);
    finger_at(1, PS4_GAME_TOUCH_MOVED, vx, vy, 951.f, 669.f);
    uint32_t pad2 = play_pad();
    int scratch = g_scratch_option;
    snprintf(why, sizeof(why), "0x%x then 0x%x, scratch %d", pad, pad2, scratch);
    check("relayout: a held note stays held, no scratch and no slide", pad == 0x10 && pad2 == 0x10 && !scratch, why);
    // Closed: another view size. UIKit reports the same contact somewhere else in the new view.
    ps4_game_mouse_set_image_area(0.f, 82.f / 466.f, 1.f, 384.f / 466.f);
    finger_at(1, PS4_GAME_TOUCH_MOVED, 610.f, 300.f, 678.f, 466.f);
    pad2 = play_pad();
    ps4_game_touch_snapshot(t);
    int slot = -1;
    for (int i = 0; i < PS4_GAME_TOUCH_MAX; i++)
        if (t[i].down) slot = i;
    snprintf(why, sizeof(why), "pad 0x%x, finger (%g, %g) travel %g", pad2, slot < 0 ? 0.f : (double)t[slot].x,
             slot < 0 ? 0.f : (double)t[slot].y, slot < 0 ? 0.f : (double)t[slot].travel);
    check("relayout: a view of another size keeps the finger's layout position",
          pad2 == 0x10 && slot >= 0 && near(t[slot].x, 896.f) && near(t[slot].y, 270.f) && t[slot].travel < 0.5f &&
              !g_scratch_option,
          why);
    // Movement after that counts again, from there: 678/960 pt per layout unit.
    finger_at(1, PS4_GAME_TOUCH_MOVED, 610.f - 40.f * 678.f / 960.f, 300.f, 678.f, 466.f);
    play_pad();
    ps4_game_touch_snapshot(t);
    snprintf(why, sizeof(why), "finger x %g, scratch %d", slot < 0 ? 0.f : (double)t[slot].x, g_scratch_option);
    check("relayout: later movement is the finger's own (40 units, a swipe)",
          slot >= 0 && fabsf(t[slot].x - 856.f) < 0.1f && g_scratch_option, why);
    finger_at(1, PS4_GAME_TOUCH_ENDED, 610.f - 40.f * 678.f / 960.f, 300.f, 678.f, 466.f);
    play_pad();
    // A new finger maps through the new layout with no offset.
    play_finger_in(2, PS4_GAME_TOUCH_BEGAN, 64.f, 270.f, 678.f, 466.f);
    pad = play_pad();
    snprintf(why, sizeof(why), "0x%x", pad);
    check("relayout: a new finger uses the new layout (Left)", pad == 0x2, why);
    play_finger_in(2, PS4_GAME_TOUCH_ENDED, 64.f, 270.f, 678.f, 466.f);
    play_pad();

    // The menu pointer: a finger resting through a relayout is still a tap where it went down.
    static Ps4GameMouseSite site = PS4_GAME_MOUSE_SITE("relayout");
    Ps4GameMouseFrame f;
    ps4_game_mouse_reset_for_test();
    ps4_game_mouse_set_image_area(0.f, 0.f, 1.f, 1.f);
    ps4_game_mouse_poll(&site, &f);
    ps4_game_mouse_unmap(300.f, 200.f, 951.f, 669.f, &nx, &ny);
    pointer_at(PS4_GAME_TOUCH_BEGAN, nx * 951.f, ny * 669.f, 951.f, 669.f);
    ps4_game_mouse_set_image_area(0.f, 0.f, 1.f, 314.5f / 669.f);
    pointer_at(PS4_GAME_TOUCH_ENDED, nx * 951.f, ny * 669.f, 951.f, 669.f);
    advance_ms(16);
    ps4_game_mouse_poll(&site, &f);
    snprintf(why, sizeof(why), "pressed %d at (%g, %g) drag %g %g", f.pressed, (double)f.press_x, (double)f.press_y,
             (double)f.drag_dx, (double)f.drag_dy);
    check("relayout: a resting finger is a tap where it went down, not a drag",
          f.pressed && near(f.press_x, 300.f) && near(f.press_y, 200.f) && f.drag_dy == 0.f, why);

    // The pause button beside the fold (book posture: the fold covers 456..496 of 951 pt).
    const Ps4ViewRect image = {0.f, 67.f, 951.f, 951.f * 9.f / 16.f};
    const Ps4ViewRect fold = {456.f, 0.f, 40.f, 669.f};
    const Ps4ViewRegionKind kind = PS4_VIEW_REGION_DIVISION;
    float from = 0.f, to = 0.f;
    const int found = ps4_view_fold_span(image, &fold, &kind, 1, PS4GPU_PAUSE_HIT_Y1 / 540.f, &from, &to);
    const float shift = ps4gpu_pause_button_shift_for_fold(from * 960.f, to * 960.f);
    snprintf(why, sizeof(why), "found %d, %g..%g, shift %g", found, (double)from * 960, (double)to * 960, (double)shift);
    check("fold: the pause button moves right of the book posture's fold",
          found && shift > 0.f && near(PS4GPU_PAUSE_HIT_X0 + shift, to * 960.f), why);
    const Ps4ViewRect level = {0.f, 455.5f, 669.f, 40.f}; // tabletop: a horizontal fold
    check("fold: a horizontal fold, no fold and a fold beside the button move nothing",
          !ps4_view_fold_span(image, &level, &kind, 1, 1.f, &from, &to) &&
              !ps4_view_fold_span(image, &fold, &kind, 0, 1.f, &from, &to) &&
              ps4gpu_pause_button_shift_for_fold(530.f, 570.f) == 0.f &&
              ps4gpu_pause_button_shift_for_fold(390.f, 430.f) == 0.f &&
              ps4gpu_pause_button_shift_for_fold(10.f, 5.f) == 0.f,
          "");
    check("fold: left when that is clearly shorter; nothing when neither side fits",
          ps4gpu_pause_button_shift_for_fold(515.f, 555.f) == -15.f &&
              ps4gpu_pause_button_shift_for_fold(0.f, 960.f) == 0.f,
          "");
    ps4_game_mouse_reset_for_test();
    ps4_game_mouse_set_image_area(0.f, 0.f, 1.f, 1.f);
    g_config.effective.pause_button = PS4_PAUSE_BUTTON_ON;
    work_setup();
    advance_ms(1000);
    play_pad();
    ps4_game_mouse_set_pause_shift(shift);
    play_pad();
    snprintf(why, sizeof(why), "old centre %d, new centre %d", p3d_pause_button_at(480.f, 20.f),
             p3d_pause_button_at(480.f + shift, 20.f));
    check("fold: the hit rectangle moves with the button",
          !p3d_pause_button_at(PS4GPU_PAUSE_HIT_X0 + 1.f, 20.f) && p3d_pause_button_at(480.f + shift, 20.f), why);
    play_finger(3, PS4_GAME_TOUCH_BEGAN, 480.f + shift, 20.f);
    play_pad();
    play_finger(3, PS4_GAME_TOUCH_ENDED, 480.f + shift, 20.f);
    pad = play_pad();
    snprintf(why, sizeof(why), "0x%x", pad);
    check("fold: a tap on the moved button is OPTIONS", pad == 0x4000, why); // OPTIONS, the game's own bit
    ps4_game_mouse_set_pause_shift(0.f);
    g_config.effective.pause_button = PS4_PAUSE_BUTTON_AUTO;
    advance_ms(1000);
}

// The hold used by the menu's L3+R3 chord (menu.cpp ps4gpu_menu_pad): fires once after 1 s held, a
// release resets it (a short press does nothing), a cancel waits for a release.
static void hold_checks(void) {
    Ps4GpuHold h = {0, 0};
    uint64_t t = 5000000;
    int fires = 0, fired_at = -1;
    for (int ms = 0; ms <= 1500; ms += 16) {
        if (ps4gpu_hold_update(&h, 1, t + (uint64_t)ms * 1000u, PS4GPU_MENU_HOLD_CHORD_MS)) {
            fires++;
            if (fired_at < 0) fired_at = ms;
        }
    }
    int short_fires = 0;
    ps4gpu_hold_update(&h, 0, t + 1600000, PS4GPU_MENU_HOLD_CHORD_MS);
    for (int ms = 0; ms <= 400; ms += 16) // an instant chord (old behaviour) and a short hold
        short_fires += ps4gpu_hold_update(&h, 1, t + 2000000 + (uint64_t)ms * 1000u, PS4GPU_MENU_HOLD_CHORD_MS);
    ps4gpu_hold_update(&h, 0, t + 2500000, PS4GPU_MENU_HOLD_CHORD_MS);
    ps4gpu_hold_update(&h, 1, t + 3000000, PS4GPU_MENU_HOLD_CHORD_MS);
    const float p100 = ps4gpu_hold_progress(&h, t + 3100000, PS4GPU_MENU_HOLD_CHORD_MS);
    const float p500 = ps4gpu_hold_progress(&h, t + 3500000, PS4GPU_MENU_HOLD_CHORD_MS);
    ps4gpu_hold_cancel(&h);
    const int cancelled = ps4gpu_hold_update(&h, 1, t + 4500000, PS4GPU_MENU_HOLD_CHORD_MS);
    char why[160];
    snprintf(why, sizeof(why), "fires %d at %d ms, short %d, progress %.2f / %.2f, after cancel %d", fires, fired_at,
             short_fires, (double)p100, (double)p500, cancelled);
    check("hold (L3+R3): fires once after 1000 ms held; a press of 400 ms does nothing; progress from 150 ms; a "
          "cancelled hold waits for a release",
          fires == 1 && fired_at >= 1000 && fired_at <= 1016 && short_fires == 0 && p100 < 0.f && p500 > 0.49f &&
              p500 < 0.51f && !cancelled,
          why);
}

// The song screen's pause button (runtime/gpu/ps4gpu/menu_gesture.h): tap = OPTIONS for one pad update,
// long press = the settings menu, leaving it cancels; shown only while note input is judged and the
// setting is on. Two fingers held still outside songs open the settings menu; three fingers do nothing.
static uint32_t idle_pad(void) { // one pad update without a running song
    const uint32_t pad = pad_frame();
    advance_ms(16);
    return pad;
}

static void pause_button_checks(void) {
    char why[240];
    uint32_t pad, any;
    ps4_game_mouse_reset_for_test();
    g_config.effective.game_mouse = 1;
    g_config.effective.pause_button = PS4_PAUSE_BUTTON_AUTO; // macOS: auto = off
    work_setup();
    advance_ms(1000);
    for (int i = 0; i < 4; i++) play_pad();
    check("pause button: hit rectangle 430..530 x 0..50 (layout), drawn at the top centre",
          ps4gpu_pause_button_hit(430.f, 0.f) && ps4gpu_pause_button_hit(529.9f, 49.9f) &&
              !ps4gpu_pause_button_hit(530.f, 20.f) && !ps4gpu_pause_button_hit(480.f, 50.f) &&
              !ps4gpu_pause_button_hit(429.9f, 20.f) && PS4GPU_PAUSE_BUTTON_X == 480.f &&
              PS4GPU_MENU_HOLD_PAUSE_BUTTON_MS == 800u && PS4GPU_MENU_HOLD_TWO_FINGER_MS == 1000u &&
              PS4GPU_MENU_HOLD_CHORD_MS == 1000u,
          "");
    // Off (auto on macOS): not drawn, and the top centre is a scratch as the middle band.
    play_finger(40, PS4_GAME_TOUCH_BEGAN, 480.f, 20.f);
    pad = play_pad();
    play_finger(40, PS4_GAME_TOUCH_ENDED, 480.f, 20.f);
    play_pad();
    snprintf(why, sizeof(why), "pad 0x%x, visible %d, p3d_pause_button_at %d", pad, g_pause_visible,
             p3d_pause_button_at(480.f, 20.f));
    check("pause button off (auto on macOS): not shown; the top centre scratches (R1) like the middle band",
          pad == 0x200 && !g_pause_visible && !p3d_pause_button_at(480.f, 20.f), why);
    for (int i = 0; i < 8; i++) play_pad();

    g_config.effective.pause_button = PS4_PAUSE_BUTTON_ON;
    play_pad();
    snprintf(why, sizeof(why), "visible %d pressed %d hold %.2f", g_pause_visible, g_pause_pressed, (double)g_pause_hold);
    check("pause button on: shown during a song, not pressed, no hold", g_pause_visible && !g_pause_pressed &&
          g_pause_hold < 0.f && p3d_pause_button_at(480.f, 20.f), why);

    // Tap: OPTIONS once, at the lift; nothing while the finger is down; then hidden for a moment.
    const int opens0 = g_menu_opens;
    play_finger(41, PS4_GAME_TOUCH_BEGAN, 472.f, 18.f);
    any = play_pad();
    const int pressed_down = g_pause_pressed;
    play_finger(41, PS4_GAME_TOUCH_MOVED, 476.f, 22.f); // a small movement on the button
    any |= play_pad();
    play_finger(41, PS4_GAME_TOUCH_ENDED, 476.f, 22.f);
    pad = play_pad();
    const uint32_t after = play_pad();
    const int hidden = !g_pause_visible;
    snprintf(why, sizeof(why), "while down 0x%x (pressed %d), lift 0x%x, after 0x%x, hidden %d, menu opens %d", any,
             pressed_down, pad, after, hidden, g_menu_opens - opens0);
    check("pause button: a tap presses OPTIONS for one pad update when the finger lifts (no note, no scratch), "
          "shown pressed while down, hidden right after",
          any == 0 && pressed_down && pad == 0x4000 && after == 0 && hidden && g_menu_opens == opens0, why);
    // A second tap right after the first (the pause menu is opening): the button is not there.
    play_finger(42, PS4_GAME_TOUCH_BEGAN, 480.f, 20.f);
    pad = play_pad();
    play_finger(42, PS4_GAME_TOUCH_ENDED, 480.f, 20.f);
    pad |= play_pad();
    snprintf(why, sizeof(why), "0x%x", pad);
    check("pause button: no second OPTIONS within 400 ms of a tap", (pad & 0x4000) == 0, why);
    for (int i = 0; i < 30; i++) play_pad();
    // A tap shorter than a frame.
    play_finger(43, PS4_GAME_TOUCH_BEGAN, 500.f, 30.f);
    play_finger(43, PS4_GAME_TOUCH_ENDED, 500.f, 30.f);
    pad = play_pad();
    snprintf(why, sizeof(why), "0x%x", pad);
    check("pause button: a tap shorter than a frame still pauses", pad == 0x4000, why);
    for (int i = 0; i < 30; i++) play_pad();

    // Long press: the settings menu at 800 ms, never OPTIONS; progress drawn after 150 ms.
    const int opens1 = g_menu_opens;
    play_finger(44, PS4_GAME_TOUCH_BEGAN, 480.f, 20.f);
    any = 0;
    float early = 0.f, mid = -1.f;
    int opened_at = -1;
    for (int i = 0; i < 60; i++) { // 960 ms
        any |= play_pad();
        if (i == 4) early = g_pause_hold;    // ~80 ms
        if (i == 24) mid = g_pause_hold;     // ~400 ms
        if (opened_at < 0 && g_menu_opens > opens1) opened_at = i * 16; // that update ran at i * 16 ms
    }
    play_finger(44, PS4_GAME_TOUCH_ENDED, 480.f, 20.f);
    any |= play_pad();
    snprintf(why, sizeof(why), "pad 0x%x, progress at 80 ms %.2f, at 400 ms %.2f, opened after %d ms (%d opens, %s)", any,
             (double)early, (double)mid, opened_at, g_menu_opens - opens1, g_menu_gesture ? g_menu_gesture : "-");
    check("pause button: a long press opens the settings menu once at 800 ms (no OPTIONS, also not at the lift); "
          "the fill shows from 150 ms",
          any == 0 && g_menu_opens == opens1 + 1 && opened_at >= 800 && opened_at <= 816 && early < 0.f &&
              mid > 0.4f && mid < 0.6f,
          why);
    for (int i = 0; i < 4; i++) play_pad();
    // Sliding off the button cancels: no OPTIONS, no menu, no scratch, also when it comes back.
    const int opens2 = g_menu_opens;
    play_finger(45, PS4_GAME_TOUCH_BEGAN, 480.f, 20.f);
    any = play_pad();
    play_finger(45, PS4_GAME_TOUCH_MOVED, 480.f, 90.f);
    any |= play_pad();
    play_finger(45, PS4_GAME_TOUCH_MOVED, 480.f, 20.f);
    for (int i = 0; i < 60; i++) any |= play_pad();
    play_finger(45, PS4_GAME_TOUCH_ENDED, 480.f, 20.f);
    any |= play_pad();
    snprintf(why, sizeof(why), "pad 0x%x, menu opens %d", any, g_menu_opens - opens2);
    check("pause button: a finger that leaves the button cancels (nothing on the lift, no menu, no scratch)",
          any == 0 && g_menu_opens == opens2, why);
    // Notes still work beside it: Up target.
    play_finger(46, PS4_GAME_TOUCH_BEGAN, 107.f, 87.f);
    pad = play_pad();
    play_finger(46, PS4_GAME_TOUCH_ENDED, 107.f, 87.f);
    play_pad();
    check("pause button: the note targets are unchanged", pad == 0x4, "");

    // The mouse (macOS): a click pauses, holding the button opens the settings menu.
    for (int i = 0; i < 30; i++) play_pad();
    at(480.f, 20.f, PS4_GAME_MOUSE_LEFT);
    any = play_pad();
    at(480.f, 20.f, 0);
    pad = play_pad();
    snprintf(why, sizeof(why), "down 0x%x, release 0x%x", any, pad);
    check("pause button: a mouse click pauses when the button is released", any == 0 && pad == 0x4000, why);
    for (int i = 0; i < 30; i++) play_pad();
    const int opens3 = g_menu_opens;
    at(482.f, 24.f, PS4_GAME_MOUSE_LEFT);
    any = 0;
    for (int i = 0; i < 55; i++) any |= play_pad();
    at(482.f, 24.f, 0);
    any |= play_pad();
    snprintf(why, sizeof(why), "pad 0x%x, menu opens %d", any, g_menu_opens - opens3);
    check("pause button: holding the mouse button on it for 800 ms opens the settings menu", any == 0 &&
          g_menu_opens == opens3 + 1, why);
    at(700.f, 300.f, 0);

    // Hidden outside songs (the game's pause menu, loading and result screens) and with the mouse off.
    for (int i = 0; i < 30; i++) play_pad();
    advance_ms(400); // no note input for 400 ms: paused
    idle_pad();
    const int shown_paused = g_pause_visible;
    play_finger(47, PS4_GAME_TOUCH_BEGAN, 480.f, 20.f);
    pad = idle_pad();
    play_finger(47, PS4_GAME_TOUCH_ENDED, 480.f, 20.f);
    pad |= idle_pad();
    play_pad();
    play_pad();
    const int shown_again = g_pause_visible;
    g_config.effective.game_mouse = 0;
    play_pad();
    const int shown_mouse_off = g_pause_visible;
    g_config.effective.game_mouse = 1;
    snprintf(why, sizeof(why), "paused: shown %d pad 0x%x; song again: shown %d; mouse off: shown %d", shown_paused, pad,
             shown_again, shown_mouse_off);
    check("pause button: hidden and inert while the song is paused, back when note input runs, hidden with "
          "[input] mouse off",
          !shown_paused && pad == 0 && shown_again && !shown_mouse_off, why);

    // Two fingers held still outside a song: the settings menu after 1 s. Three fingers: nothing.
    advance_ms(400);
    idle_pad();
    const int opens4 = g_menu_opens;
    play_finger(50, PS4_GAME_TOUCH_BEGAN, 300.f, 200.f);
    idle_pad();
    play_finger(51, PS4_GAME_TOUCH_BEGAN, 600.f, 300.f);
    float p_early = 0.f, p_mid = -1.f;
    int opened2 = -1;
    for (int i = 0; i < 70; i++) {
        idle_pad();
        if (i == 5) p_early = g_menu_hold;
        if (i == 31) p_mid = g_menu_hold;
        if (opened2 < 0 && g_menu_opens > opens4) opened2 = i * 16;
    }
    const float p_after = g_menu_hold;
    play_finger(50, PS4_GAME_TOUCH_ENDED, 300.f, 200.f);
    play_finger(51, PS4_GAME_TOUCH_ENDED, 600.f, 300.f);
    idle_pad();
    snprintf(why, sizeof(why), "opened after %d ms (%d opens), progress %.2f / %.2f / after %.2f", opened2,
             g_menu_opens - opens4, (double)p_early, (double)p_mid, (double)p_after);
    check("two fingers held still outside a song open the settings menu once after 1 s, with progress from 150 ms",
          g_menu_opens == opens4 + 1 && opened2 >= 1000 && opened2 <= 1016 && p_early < 0.f && p_mid > 0.4f &&
              p_mid < 0.6f && p_after < 0.f,
          why);
    const int opens5 = g_menu_opens;
    play_finger(52, PS4_GAME_TOUCH_BEGAN, 300.f, 200.f);
    play_finger(53, PS4_GAME_TOUCH_BEGAN, 600.f, 300.f);
    for (int i = 0; i < 20; i++) idle_pad();
    play_finger(53, PS4_GAME_TOUCH_MOVED, 620.f, 300.f); // 20 units: more than the slop
    for (int i = 0; i < 80; i++) idle_pad();
    play_finger(52, PS4_GAME_TOUCH_ENDED, 300.f, 200.f);
    play_finger(53, PS4_GAME_TOUCH_ENDED, 620.f, 300.f);
    idle_pad();
    const int moved_opens = g_menu_opens - opens5;
    play_finger(54, PS4_GAME_TOUCH_BEGAN, 200.f, 200.f);
    play_finger(55, PS4_GAME_TOUCH_BEGAN, 480.f, 300.f);
    play_finger(56, PS4_GAME_TOUCH_BEGAN, 700.f, 200.f);
    for (int i = 0; i < 130; i++) idle_pad(); // three fingers for 2 s
    play_finger(54, PS4_GAME_TOUCH_ENDED, 200.f, 200.f);
    play_finger(55, PS4_GAME_TOUCH_ENDED, 480.f, 300.f);
    play_finger(56, PS4_GAME_TOUCH_ENDED, 700.f, 200.f);
    idle_pad();
    const int three_opens = g_menu_opens - opens5 - moved_opens;
    play_finger(57, PS4_GAME_TOUCH_BEGAN, 480.f, 300.f);
    for (int i = 0; i < 130; i++) idle_pad(); // one finger for 2 s
    play_finger(57, PS4_GAME_TOUCH_ENDED, 480.f, 300.f);
    idle_pad();
    const int one_opens = g_menu_opens - opens5 - moved_opens - three_opens;
    // During a song: two fingers holding notes for 2 s are notes, never the menu.
    for (int i = 0; i < 4; i++) play_pad();
    play_finger(58, PS4_GAME_TOUCH_BEGAN, 107.f, 453.f);
    play_finger(59, PS4_GAME_TOUCH_BEGAN, 853.f, 453.f);
    uint32_t held = 0;
    for (int i = 0; i < 130; i++) held = play_pad();
    play_finger(58, PS4_GAME_TOUCH_ENDED, 107.f, 453.f);
    play_finger(59, PS4_GAME_TOUCH_ENDED, 853.f, 453.f);
    play_pad();
    const int song_opens = g_menu_opens - opens5 - moved_opens - three_opens - one_opens;
    snprintf(why, sizeof(why), "moved %d, three fingers %d, one finger %d, during a song %d (held 0x%x)", moved_opens,
             three_opens, one_opens, song_opens, held);
    check("settings menu gestures: moving fingers cancel the two-finger hold; three fingers, one finger, and two "
          "fingers holding notes during a song open nothing",
          moved_opens == 0 && three_opens == 0 && one_opens == 0 && song_opens == 0 && held == 0x88, why);
    g_config.effective.pause_button = PS4_PAUSE_BUTTON_AUTO;
    advance_ms(1000);
}

static void play_checks(void) {
    char why[240];
    uint32_t pad, pad2;
    ps4_game_mouse_reset_for_test();
    g_config.effective.game_mouse = 1;
    work_setup();
    advance_ms(1000);
    check("play zones: the six drawn targets, scratch between the bands (also at the top centre: the pause "
          "button is not a zone)",
          p3d_touch_play_zone(107.f, 87.f) == 0x4 && p3d_touch_play_zone(64.f, 270.f) == 0x2 &&
              p3d_touch_play_zone(107.f, 453.f) == 0x8 && p3d_touch_play_zone(853.f, 87.f) == 0x40 &&
              p3d_touch_play_zone(896.f, 270.f) == 0x10 && p3d_touch_play_zone(853.f, 453.f) == 0x80 &&
              p3d_touch_play_zone(400.f, 300.f) == 0x100 && p3d_touch_play_zone(560.f, 300.f) == 0x200 &&
              p3d_touch_play_zone(480.f, 20.f) == 0x200,
          "");
    // Generous areas: every point of a band belongs to its nearest target (not to a third of the height).
    check("play zones: the nearest target wins inside a band (corners, edges, the inner side of the band)",
          p3d_touch_play_zone(2.f, 2.f) == 0x4 && p3d_touch_play_zone(300.f, 100.f) == 0x4 &&
              p3d_touch_play_zone(5.f, 535.f) == 0x8 && p3d_touch_play_zone(329.f, 270.f) == 0x2 &&
              p3d_touch_play_zone(958.f, 2.f) == 0x40 && p3d_touch_play_zone(631.f, 440.f) == 0x80 &&
              p3d_touch_play_zone(700.f, 270.f) == 0x10,
          "");
    // The line between Up (107, 87) and Left (64, 270) is slanted: at the left edge it is higher than at
    // the band's inner side (thirds would cut at y = 180 everywhere).
    check("play zones: the border between two targets is the line of equal distance, not y = 180",
          p3d_touch_play_zone(10.f, 185.f) == 0x2 && p3d_touch_play_zone(300.f, 185.f) == 0x4 &&
              p3d_touch_play_zone(10.f, 150.f) == 0x4 && p3d_touch_play_zone(300.f, 240.f) == 0x2,
          "");
    check("play follow: a finger keeps its button near the border and changes it only when another target is "
          "nearer by more than the margin",
          p3d_touch_play_follow(0x4, 107.f, 87.f) == 0x4 && p3d_touch_play_follow(0x4, 85.f, 185.f) == 0x4 &&
              p3d_touch_play_follow(0x4, 85.f, 200.f) == 0x2 && p3d_touch_play_follow(0x2, 85.f, 170.f) == 0x2 &&
              p3d_touch_play_follow(0x2, 85.f, 150.f) == 0x4 && p3d_touch_play_follow(0x100, 85.f, 150.f) == 0x100,
          "");
    // No song: fingers are not buttons (the pointer's own tap path is not used by these events).
    play_finger(1, PS4_GAME_TOUCH_BEGAN, 62.f, 270.f);
    pad = pad_frame();
    advance_ms(16);
    pad |= pad_frame();
    check("play: without a running song a finger presses no note button", pad == 0, "");
    // The song starts under that finger: it stays nothing until it lifts.
    play_pad();
    pad = play_pad();
    pad |= play_pad();
    play_finger(1, PS4_GAME_TOUCH_MOVED, 262.f, 270.f); // not even a swipe
    pad |= play_pad();
    play_finger(1, PS4_GAME_TOUCH_ENDED, 262.f, 270.f);
    check("play: a finger that was down before the song started presses nothing, also when it swipes", pad == 0, "");
    // A hold: down between two pad updates, 7 ms before the next one.
    play_pad();
    g_now_us -= 7000;
    play_finger(2, PS4_GAME_TOUCH_BEGAN, 70.f, 250.f);
    g_now_us += 7000;
    pad = play_pad();
    pad2 = play_pad();
    uint32_t held = play_pad();
    play_finger(2, PS4_GAME_TOUCH_ENDED, 70.f, 250.f);
    const uint32_t after = play_pad();
    int n;
    double avg, max;
    p3d_touch_play_stats(&n, &avg, &max);
    snprintf(why, sizeof(why), "pad 0x%x 0x%x 0x%x then 0x%x; %d press(es), %.1f ms", pad, pad2, held, after, n, avg);
    check("play: a finger on the Left target holds Left from the next pad update until it lifts",
          pad == 0x2 && pad2 == 0x2 && held == 0x2 && after == 0, why);
    check("play: the touch-to-pad-update time of the press is measured (7 ms)", n == 1 && fabs(avg - 7.0) < 0.01 &&
                                                                                 fabs(max - 7.0) < 0.01,
          why);
    // A tap shorter than a frame still presses for one update.
    play_finger(3, PS4_GAME_TOUCH_BEGAN, 852.f, 456.f);
    play_finger(3, PS4_GAME_TOUCH_ENDED, 852.f, 456.f);
    pad = play_pad();
    pad2 = play_pad();
    snprintf(why, sizeof(why), "pad 0x%x then 0x%x", pad, pad2);
    check("play: a tap that begins and ends between two pad updates presses Cross for one update", pad == 0x80 &&
                                                                                                  pad2 == 0, why);
    // Two fingers, then a third; lifting one keeps the others (and is no scratch: the game's own touch
    // path would take the lift of the first of two touches for a swipe of the second).
    play_finger(4, PS4_GAME_TOUCH_BEGAN, 62.f, 270.f);
    play_finger(5, PS4_GAME_TOUCH_BEGAN, 898.f, 270.f);
    pad = play_pad();
    play_finger(6, PS4_GAME_TOUCH_BEGAN, 108.f, 86.f);
    pad2 = play_pad();
    play_finger(4, PS4_GAME_TOUCH_ENDED, 62.f, 270.f);
    held = play_pad();
    uint32_t more = play_pad() | play_pad();
    play_finger(5, PS4_GAME_TOUCH_ENDED, 898.f, 270.f);
    play_finger(6, PS4_GAME_TOUCH_ENDED, 108.f, 86.f);
    snprintf(why, sizeof(why), "0x%x, 0x%x, 0x%x, 0x%x, then 0x%x", pad, pad2, held, more, play_pad());
    check("play: one finger per button: Left + Circle together, Up added, Left released alone, no scratch from a lift",
          pad == 0x12 && pad2 == 0x16 && held == 0x14 && more == 0x14, why);
    // Scratch 1: a finger that goes down between the bands scratches at once. With the game's option off
    // the hook answers the option test for exactly that frame.
    play_pad();
    const int option_idle = g_scratch_option;
    play_finger(7, PS4_GAME_TOUCH_BEGAN, 560.f, 300.f);
    pad = play_pad();
    const int option_scratch = g_scratch_option;
    pad2 = play_pad();
    const int option_after = g_scratch_option;
    play_finger(7, PS4_GAME_TOUCH_MOVED, 620.f, 300.f); // it moves on fast: still the same scratch
    held = play_pad();
    play_finger(7, PS4_GAME_TOUCH_MOVED, 680.f, 300.f);
    held |= play_pad();
    play_finger(7, PS4_GAME_TOUCH_ENDED, 680.f, 300.f);
    held |= play_pad();
    snprintf(why, sizeof(why), "0x%x then 0x%x, moving on 0x%x; option test %d, %d, %d", pad, pad2, held, option_idle,
             option_scratch, option_after);
    check("play: a finger between the bands presses R1 (scratch) once, not held, and its own movement adds none",
          pad == 0x200 && pad2 == 0 && held == 0, why);
    check("play: the game's L1/R1 scratch option test is answered true only in the frame that carries a finger's scratch",
          option_idle == 0 && option_scratch == 1 && option_after == 0, why);
    // Scratch 2: a swipe anywhere, the game's rule. On a note target the note stays held.
    play_finger(8, PS4_GAME_TOUCH_BEGAN, 108.f, 456.f);
    pad = play_pad();
    play_finger(8, PS4_GAME_TOUCH_MOVED, 116.f, 456.f); // 8 units in a frame: 4 ahead of the smoothed position
    pad2 = play_pad();
    play_finger(8, PS4_GAME_TOUCH_MOVED, 124.f, 456.f); // 6 ahead
    pad2 |= play_pad();
    play_finger(8, PS4_GAME_TOUCH_MOVED, 132.f, 456.f); // 7 ahead: a slow slide is no swipe (below 10)
    pad2 |= play_pad();
    play_finger(8, PS4_GAME_TOUCH_MOVED, 132.f, 426.f); // 30 units up in one frame: 15.5 ahead -> swipe
    held = play_pad();
    const int option_swipe = g_scratch_option;
    play_finger(8, PS4_GAME_TOUCH_MOVED, 132.f, 396.f); // the same movement goes on: no second swipe
    uint32_t next = play_pad();
    for (int i = 0; i < 6; i++) { // ... also after the 5-frame cooldown
        play_finger(8, PS4_GAME_TOUCH_MOVED, 132.f, 366.f - 30.f * (float)i);
        next |= play_pad();
    }
    snprintf(why, sizeof(why), "0x%x, slow 0x%x, swipe 0x%x (option %d), going on 0x%x", pad, pad2, held, option_swipe, next);
    check("play: a finger on Down holds Down; a slow slide is nothing; 30 units in a frame is a swipe = L1 once "
          "(scratch) with Down still held; the same movement going on is the same swipe",
          pad == 0x8 && pad2 == 0x8 && held == 0x108 && option_swipe == 1 && (next & 0x300) == 0, why);
    // It turns back (more than 60 degrees): the next swipe.
    play_finger(8, PS4_GAME_TOUCH_MOVED, 132.f, 216.f + 40.f);
    more = play_pad();
    play_finger(8, PS4_GAME_TOUCH_MOVED, 132.f, 216.f + 80.f);
    more |= play_pad();
    play_finger(8, PS4_GAME_TOUCH_ENDED, 132.f, 216.f + 80.f);
    play_pad();
    snprintf(why, sizeof(why), "0x%x", more);
    check("play: the finger turns back: a new swipe (scratch again)", (more & 0x300) != 0, why);
    for (int i = 0; i < 8; i++) play_pad();
    // A flick shorter than a frame (down, 40 units, up between two pad updates) on the right side: R1,
    // with the note it started on.
    play_finger(14, PS4_GAME_TOUCH_BEGAN, 853.f, 87.f);
    play_finger(14, PS4_GAME_TOUCH_MOVED, 833.f, 107.f);
    play_finger(14, PS4_GAME_TOUCH_ENDED, 823.f, 117.f);
    pad = play_pad();
    pad2 = play_pad();
    snprintf(why, sizeof(why), "0x%x then 0x%x", pad, pad2);
    check("play: a flick that starts on Triangle and ends within one frame presses Triangle and R1 for one update",
          pad == 0x240 && pad2 == 0, why);
    for (int i = 0; i < 8; i++) play_pad();
    // Two scratches in consecutive updates: the second uses the other button (a held one is no new press).
    play_finger(15, PS4_GAME_TOUCH_BEGAN, 560.f, 300.f);
    pad = play_pad();
    play_finger(16, PS4_GAME_TOUCH_BEGAN, 600.f, 200.f);
    pad2 = play_pad();
    play_finger(15, PS4_GAME_TOUCH_ENDED, 560.f, 300.f);
    play_finger(16, PS4_GAME_TOUCH_ENDED, 600.f, 200.f);
    snprintf(why, sizeof(why), "0x%x then 0x%x", pad, pad2);
    check("play: scratches in two consecutive updates press R1, then L1", pad == 0x200 && pad2 == 0x100, why);
    for (int i = 0; i < 8; i++) play_pad();
    // The button follows the finger: Up -> Left by a slow slide (no swipe), in one update; a hold survives
    // a small movement.
    play_finger(17, PS4_GAME_TOUCH_BEGAN, 107.f, 87.f);
    pad = play_pad();
    play_finger(17, PS4_GAME_TOUCH_MOVED, 101.f, 95.f); // a small movement
    pad2 = play_pad();
    uint32_t seen = 0, both = 0;
    float fx = 101.f, fy = 95.f;
    for (int i = 0; i < 40; i++) { // 4.6 units per frame towards Left
        fx -= 1.f;
        fy += 4.5f;
        play_finger(17, PS4_GAME_TOUCH_MOVED, fx, fy);
        const uint32_t now = play_pad();
        seen |= now;
        if ((now & 0x6) == 0x6) both = 1;
        held = now;
    }
    play_finger(17, PS4_GAME_TOUCH_ENDED, fx, fy);
    next = play_pad();
    snprintf(why, sizeof(why), "0x%x, 0x%x, during the slide 0x%x (both at once %u), at the end 0x%x, lifted 0x%x", pad, pad2,
             seen, both, held, next);
    check("play: a finger sliding slowly from Up to Left releases Up and presses Left (never both, no scratch); "
          "a small movement keeps the button",
          pad == 0x4 && pad2 == 0x4 && seen == 0x6 && !both && held == 0x2 && next == 0, why);
    // The song stopping under a finger (the pause button has its own checks: pause_button_checks).
    play_finger(10, PS4_GAME_TOUCH_BEGAN, 62.f, 270.f);
    pad = play_pad();
    advance_ms(400); // no note-input frames: paused or over
    pad2 = pad_frame();
    advance_ms(16);
    play_pad();
    held = play_pad(); // running again, the same finger still down
    play_finger(10, PS4_GAME_TOUCH_ENDED, 62.f, 270.f);
    snprintf(why, sizeof(why), "0x%x, paused 0x%x, resumed 0x%x", pad, pad2, held);
    check("play: when the song stops the finger's button is released and stays released", pad == 0x2 && pad2 == 0 &&
                                                                                           held == 0, why);
    // Pillarbox bars (a 2000x720 view: the image is 1280 px wide, so 360 px bars on both sides; layout x < 0
    // and x >= 960) and the top bar of a tall view (1280x1378: the image is 1280x720, bars above and below).
    // A finger that goes down in a side bar scratches at once on its side and never presses a note.
    {
        const float vw = 2000.f, vh = 720.f;
        uint32_t p3, p4, p5, p6, orall;
        play_finger_in(11, PS4_GAME_TOUCH_BEGAN, -100.f, 300.f, vw, vh);
        pad = play_pad();
        play_finger_in(11, PS4_GAME_TOUCH_ENDED, -100.f, 300.f, vw, vh);
        pad2 = play_pad();
        snprintf(why, sizeof(why), "0x%x then 0x%x", pad, pad2);
        check("play: a finger that goes down in the left bar scratches (L1) at once, no note, nothing after its lift",
              pad == 0x100 && pad2 == 0, why);
        play_finger_in(11, PS4_GAME_TOUCH_BEGAN, 1060.f, 300.f, vw, vh);
        pad = play_pad();
        play_finger_in(11, PS4_GAME_TOUCH_ENDED, 1060.f, 300.f, vw, vh);
        pad2 = play_pad();
        snprintf(why, sizeof(why), "0x%x then 0x%x", pad, pad2);
        check("play: a finger that goes down in the right bar scratches (R1) at once, no note",
              pad == 0x200 && pad2 == 0, why);
        // Outside a song (paused: no note-input frames) a bar touch does nothing, and the next song frame is clean.
        advance_ms(400);
        play_finger_in(11, PS4_GAME_TOUCH_BEGAN, -100.f, 300.f, vw, vh);
        pad = pad_frame();
        play_finger_in(11, PS4_GAME_TOUCH_ENDED, -100.f, 300.f, vw, vh);
        advance_ms(16);
        play_pad();
        pad2 = play_pad();
        snprintf(why, sizeof(why), "0x%x, resumed 0x%x", pad, pad2);
        check("play: a touch in a bar while no song is played does nothing", pad == 0 && pad2 == 0, why);
        // A swipe that starts in the left bar: the touch-down scratch, the same movement (through the bar into
        // the image) adds none, a turn scratches again by the game's rule.
        play_finger_in(14, PS4_GAME_TOUCH_BEGAN, -200.f, 300.f, vw, vh);
        pad = play_pad();
        play_finger_in(14, PS4_GAME_TOUCH_MOVED, -120.f, 300.f, vw, vh);
        p3 = play_pad();
        play_finger_in(14, PS4_GAME_TOUCH_MOVED, -40.f, 300.f, vw, vh);
        p4 = play_pad();
        play_finger_in(14, PS4_GAME_TOUCH_MOVED, 40.f, 300.f, vw, vh);
        p5 = play_pad();
        play_finger_in(14, PS4_GAME_TOUCH_MOVED, -40.f, 300.f, vw, vh);
        play_pad();
        play_finger_in(14, PS4_GAME_TOUCH_MOVED, -120.f, 300.f, vw, vh);
        p6 = play_pad();
        play_finger_in(14, PS4_GAME_TOUCH_ENDED, -120.f, 300.f, vw, vh);
        snprintf(why, sizeof(why), "0x%x, 0x%x, 0x%x, turn 0x%x", pad, p3, p4, p6);
        check("play: a swipe from the left bar: the touch-down scratch, the same movement adds none, a turn scratches",
              pad == 0x100 && p3 == 0 && p4 == 0 && p5 == 0 && p6 == 0x100, why);
        // A finger from the left bar slides into the Up target: it never presses Up (its scratch only).
        play_finger_in(15, PS4_GAME_TOUCH_BEGAN, -100.f, 87.f, vw, vh);
        orall = play_pad();
        play_finger_in(15, PS4_GAME_TOUCH_MOVED, -20.f, 87.f, vw, vh);
        orall |= play_pad();
        play_finger_in(15, PS4_GAME_TOUCH_MOVED, 60.f, 87.f, vw, vh);
        orall |= play_pad();
        for (int k = 0; k < 3; k++) {
            play_finger_in(15, PS4_GAME_TOUCH_MOVED, 107.f, 87.f, vw, vh);
            orall |= play_pad();
        }
        play_finger_in(15, PS4_GAME_TOUCH_ENDED, 107.f, 87.f, vw, vh);
        orall |= play_pad();
        snprintf(why, sizeof(why), "0x%x over the whole slide", orall);
        // (The scratch is L1, or R1 when the previous update already carried one: the game needs a new press.)
        check("play: a finger from the left bar slides into the Up target: no note, only the scratch",
              (orall & ~0x300u) == 0 && (orall & 0x300u) != 0, why);
        // The same from the right bar into the Circle target.
        play_finger_in(16, PS4_GAME_TOUCH_BEGAN, 1060.f, 270.f, vw, vh);
        orall = play_pad();
        play_finger_in(16, PS4_GAME_TOUCH_MOVED, 1000.f, 270.f, vw, vh);
        orall |= play_pad();
        play_finger_in(16, PS4_GAME_TOUCH_MOVED, 930.f, 270.f, vw, vh);
        orall |= play_pad();
        for (int k = 0; k < 3; k++) {
            play_finger_in(16, PS4_GAME_TOUCH_MOVED, 896.f, 270.f, vw, vh);
            orall |= play_pad();
        }
        play_finger_in(16, PS4_GAME_TOUCH_ENDED, 896.f, 270.f, vw, vh);
        orall |= play_pad();
        snprintf(why, sizeof(why), "0x%x over the whole slide", orall);
        check("play: a finger from the right bar slides into the Circle target: no note, only the scratch",
              (orall & ~0x300u) == 0 && (orall & 0x300u) != 0, why);
        // The top bar of a tall view keeps today's behaviour: nothing.
        play_finger_in(17, PS4_GAME_TOUCH_BEGAN, 500.f, -50.f, 1280.f, 1378.f);
        pad = play_pad();
        play_finger_in(17, PS4_GAME_TOUCH_ENDED, 500.f, -50.f, 1280.f, 1378.f);
        pad2 = play_pad();
        snprintf(why, sizeof(why), "0x%x then 0x%x", pad, pad2);
        check("play: a finger in the top bar (tall view) presses nothing", pad == 0 && pad2 == 0, why);
    }
    g_config.effective.game_mouse = 0;
    play_finger(12, PS4_GAME_TOUCH_BEGAN, 62.f, 270.f);
    pad = play_pad();
    pad |= play_pad();
    play_finger(12, PS4_GAME_TOUCH_ENDED, 62.f, 270.f);
    check("play: [input] mouse off: fingers press nothing", pad == 0, "");
    g_config.effective.game_mouse = 1;
    // The settings menu opens (the host reports the pointer leaving): every finger is up.
    play_finger(13, PS4_GAME_TOUCH_BEGAN, 62.f, 270.f);
    pad = play_pad();
    ps4_game_mouse_leave();
    pad2 = play_pad();
    snprintf(why, sizeof(why), "0x%x then 0x%x", pad, pad2);
    check("play: when the pointer leaves (settings menu) held buttons are released", pad == 0x2 && pad2 == 0, why);
    // The game's option is on: the hook leaves the answer alone.
    g_ctx.rax = 0x1201;
    ps4_hook_p3d_scratch_option(&g_ctx);
    check("play: with the game's own L1/R1 scratch option on the option hook changes nothing", g_ctx.rax == 0x1201, "");
    // The script's finger is a finger too.
    ps4_game_mouse_reset_for_test();
    setenv("PS4_MOUSE_SCRIPT", "tdown@100000:898,270,tup@100200", 1);
    g_now_us = 99900000;
    play_pad();
    g_now_us = 100005000;
    pad = play_pad();
    g_now_us = 100100000;
    pad2 = play_pad();
    g_now_us = 100210000;
    held = play_pad();
    snprintf(why, sizeof(why), "0x%x, 0x%x, after tup 0x%x", pad, pad2, held);
    check("play: PS4_MOUSE_SCRIPT's finger holds Circle from tdown to tup", pad == 0x10 && pad2 == 0x10 && held == 0, why);
    unsetenv("PS4_MOUSE_SCRIPT");
    advance_ms(1000);
}

// Persona 5's menus have the same lists at other places. One tap on each: the row under it is chosen and confirmed.
static uint32_t p5_list_tap(uint64_t caller, int rows, int count, float x, float y) {
    uint64_t moved;
    uint32_t pad = 0;
    advance_ms(400);
    list_setup(caller, rows, count, 0);
    frame(0, 0, &moved);
    finger_tap(x, y);
    for (int i = 0; i < 4; i++) pad |= frame(0, 0, &moved);
    return pad;
}
static void p5_rows_tap(float x, float y, uint32_t *pad) { // the rows menu, until its cursor rests
    advance_ms(400);
    for (int i = 0; i < 12; i++) {
        *pad |= pad_frame();
        g_ctx.r12 = kWork;
        g_ctx.rax = 0;
        ps4_hook_p3d_ms_rows_up(&g_ctx);
        if (g_ctx.rax & 0xff) {
            wr16(kWork + 0xabc, rd16(kWork + 0xabc) - 1);
        } else {
            g_ctx.rax = 0;
            ps4_hook_p3d_ms_rows_down(&g_ctx);
            if (g_ctx.rax & 0xff) wr16(kWork + 0xabc, rd16(kWork + 0xabc) + 1);
        }
        if (!i) finger_tap(x, y);
        advance_ms(16);
    }
}
static void persona5_checks(void) {
    static const struct {
        const char *name;
        uint64_t caller;
        int rows, count;
        float x, y;
        int item;
    } kTaps[] = {
        {"tutorial list", 0x176579, 8, 13, 460.f, 300.f, 3},
        {"social characters", 0x12135a, 8, 8, 200.f, 198.f, 2},
        {"social events", 0x1203fe, 5, 5, 500.f, 210.f, 1},
        {"collection menu", 0xde79b, 10, 3, 730.f, 248.f, 1},
        {"score list", 0xdf506, 5, 100, 500.f, 240.f, 1},
        {"costume menu above the gap", 0x102b0d, 10, 10, 200.f, 140.f, 2},
        {"costume menu below the gap", 0x102b0d, 10, 10, 200.f, 293.f, 6},
    };
    char why[200], name[120];
    ps4_game_mouse_reset_for_test();
    g_config.effective.game_mouse = 1;
    for (size_t i = 0; i < sizeof kTaps / sizeof *kTaps; i++) {
        const uint32_t pad = p5_list_tap(kTaps[i].caller, kTaps[i].rows, kTaps[i].count, kTaps[i].x, kTaps[i].y);
        snprintf(name, sizeof name, "Persona 5: %s: a tap chooses the row under it and confirms", kTaps[i].name);
        snprintf(why, sizeof why, "pad 0x%x row=%u", pad, rd32(ROW));
        check(name, pad == 0x80 && rd32(ROW) == (uint32_t)kTaps[i].item, why);
    }
    uint32_t pad = p5_list_tap(0x102b0d, 10, 10, 200.f, 262.f);
    check("Persona 5: costume menu: a tap in the gap does nothing", pad == 0 && rd32(ROW) == 0, "");
    pad = p5_list_tap(0x102994, 8, 22, 200.f, 171.f);
    check("Persona 5: costume list: the first tap on a row only chooses it", pad == 0 && rd32(ROW) == 3, "");
    pad = p5_list_tap(0x176579, 8, 13, 610.f, 60.f);
    check("Persona 5: tutorial list: a tap on the tab 'Game Help' presses R1", pad == 0x200 && rd32(ROW) == 0, "");
    pad = p5_list_tap(0xdf506, 5, 100, 870.f, 75.f);
    check("Persona 5: score list: a tap on the right tabs presses Right", pad == 1 && rd32(ROW) == 0, "");

    // The dancers before a song: NEXT and boxes 126 apart, also when the list is scrolled.
    static const struct { int top, row; float x, y; } kRows[] = {{0, 2, 200.f, 302.f}, {0, 3, 220.f, 430.f}, {4, 6, 160.f, 335.f}, {4, 7, 200.f, 430.f}};
    for (size_t i = 0; i < sizeof kRows / sizeof *kRows; i++) {
        ps4_game_mouse_reset_for_test();
        work_setup();
        wr16(kWork + 0x20b8, 8);
        wr16(kWork + 0xabc, kRows[i].top + 1);
        wr16(kWork + 0xac0, kRows[i].top);
        pad = 0;
        p5_rows_tap(kRows[i].x, kRows[i].y, &pad);
        snprintf(why, sizeof why, "case %zu: pad 0x%x row=%d", i, pad, rd16(kWork + 0xabc));
        check("Persona 5: dancers: a tap goes to the box under it", pad == 0x80 && rd16(kWork + 0xabc) == kRows[i].row, why);
    }
    // The window with the partners hangs at the partner's box.
    static const struct { int row; float x, y; } kPartner[] = {{2, 467.f, 221.f}, {3, 505.f, 354.f}};
    for (size_t i = 0; i < sizeof kPartner / sizeof *kPartner; i++) {
        ps4_game_mouse_reset_for_test();
        work_setup();
        wr16(kWork + 0x20e2, 6);
        wr16(kWork + 0xabc, kPartner[i].row);
        advance_ms(400);
        chara_frame();
        finger_tap(kPartner[i].x, kPartner[i].y);
        pad = 0;
        for (int k = 0; k < 8; k++) pad |= chara_frame();
        snprintf(why, sizeof why, "row %d: pad 0x%x cursor=%d", kPartner[i].row, pad, CHARA_CUR);
        check("Persona 5: partners: a tap chooses the name under it", pad == 0x80 && CHARA_CUR == 2, why);
    }
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "p5")) {
        g_look = 5;
        ps4_game_mouse_set_clock_for_test(fake_clock);
        persona5_checks();
        printf("SUMMARY pass=%d fail=%d\n", g_pass, g_fail);
        return g_fail ? 1 : 0;
    }
    ps4_game_mouse_set_clock_for_test(fake_clock);
    map_checks();
    image_area_checks();
    script_checks();
    poll_checks();
    script_replay_checks();
    list_checks();
    main_menu_checks();
    song_list_checks();
    option_list_checks();
    result_checks();
    step_menu_checks();
    yesno_checks();
    sort_menu_checks();
    gesture_checks();
    touch_script_checks();
    touch_list_checks();
    touch_legend_checks();
    touch_step_checks();
    menus2_checks();
    play_checks();
    relayout_checks();
    hold_checks();
    pause_button_checks();
    touch_draw_checks(); // its final case disables the song list's draw offset for the rest of the process
    fallback_checks();
    legend_checks(); // last: its final case disables the legend for the rest of the process
    printf("SUMMARY pass=%d fail=%d\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
