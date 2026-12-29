// Fixture for games/p3d/p3d_dev_control.c: a made-up title, main menu, music select, menus before a song,
// config menu and song that react to the pad bits and to the start `play` hands over, driven only by the
// control file.
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "p3d_dev_control.h"
#include "p3d_progress.h"
#include "ps4_config.h"
#include "ps4_game_mouse.h"

static uint32_t g_left_out;
void p3d_quality_leave_out(uint32_t effects) { g_left_out = effects; }
static uint64_t g_clock = 1000000;
uint64_t ps4_game_mouse_now_us(void) { return g_clock; }
static Ps4Config g_config;
Ps4Config *ps4_config_get(void) { return &g_config; }
static int g_fingers, g_taps;
static float g_finger_x, g_finger_y;
void ps4_game_mouse_host_touch(int phase, float x, float y, float w, float h) {
    assert(w == 960 && h == 540);
    if (phase == PS4_GAME_TOUCH_BEGAN) assert(!g_fingers), g_fingers++;
    if (phase == PS4_GAME_TOUCH_ENDED) g_fingers--, g_taps++;
    g_finger_x = x * w, g_finger_y = y * h;
}

enum { TITLE, MENU, LIST, DRESS, SETTINGS, MODES, START, LOADING, SONG, CONFIG,
       LINES, SKIP, ASK, HELP }; // the start of a new save: message, choice, "Begin the tutorial?", help
static const char *const kNames[] = {"title screen", "main menu", "song list", "costume and partner menu",
                                     "game settings menu", "game mode menu", "start / return", "dance scene", "note input", "config menu",
                                     "message window", "choice window", "yes/no choice", ""};
static int g_at = TITLE, g_cursor, g_presses, g_load, g_starts;
static P3dDevStart g_started;
static uint32_t g_before;
static int g_new_save, g_save, g_action = -1;
void p3d_persona4_screen(const char *name) { (void)name; }

int p3d_progress_request(int action) {
    if (g_save) g_action = action;
    return g_save;
}

static int items(void) { return g_at == MENU ? 7 : g_at == LIST ? 1 : g_at == SKIP ? 5 : g_at == ASK ? 2 : g_at == SETTINGS || g_at == MODES ? 4 : -1; }

static void go(int at) { g_at = at, g_cursor = at == MENU ? 2 : 0; }

// The music select's first state: starts the song `play` waits with, or shows the list.
static void music_select(void) {
    if (!p3d_dev_start_wanted()) {
        go(LIST);
        return;
    }
    assert(p3d_dev_take_start(&g_started) == 1 && p3d_dev_take_start(&g_started) == 0);
    g_starts++;
    go(LOADING), g_load = 200;
}

static void frame(void) {
    g_clock += 16667;
    const uint32_t bits = p3d_dev_pad(), pressed = bits & ~g_before;
    g_before = bits;
    if (pressed) g_presses++;
    if (pressed & 0x80) switch (g_at) {
        case TITLE:
            if (p3d_dev_skip_menu()) music_select();
            else go(g_new_save ? LINES : MENU);
            break;
        case SKIP:
            assert(g_cursor == 3); // End event
            go(ASK);
            break;
        case ASK:
            assert(g_cursor == 1); // No
            go(HELP);
            break;
        case HELP:
            go(MENU);
            break;
        case MENU:
            assert(g_cursor == 0 || g_cursor == 4);
            if (g_cursor) go(CONFIG);
            else music_select();
            break;
        }
    else if (pressed & 0x4000 && g_at == LINES) go(SKIP);
    else if (pressed & 0x04 && g_at == SKIP) g_cursor = (g_cursor + 4) % 5;
    else if (pressed & 0x08 && g_at == ASK) g_cursor ^= 1;
    else if (pressed & 0x10 && g_at == CONFIG) go(MENU);
    else if (pressed & 0x10 && g_at > MENU && g_at < LOADING) go(g_at - 1);
    if (g_at == LOADING && --g_load == 0) g_at = SONG;
    if (g_at == SONG) p3d_dev_screen("dance scene", -1, -1);
    if (g_at == HELP) return; // this window is not reported
    p3d_dev_screen(kNames[g_at], g_at == SKIP ? -1 : g_cursor, items());
    if (items() > 0 && g_at < LINES) {
        const int item = p3d_dev_select(g_cursor, items());
        if (item >= 0) g_cursor = item;
    }
}

static void command(const char *path, const char *text) {
    FILE *f = fopen(path, "a");
    assert(f && fprintf(f, "%s\n", text) > 0 && fclose(f) == 0);
}

static void run(int frames) { while (frames--) frame(); }

int main(int argc, char **argv) {
    assert(argc == 2);
    const char *path = argv[1];
    // Off without the variable: nothing pressed, nothing hidden.
    if (!getenv("PS4_DEV_CONTROL")) {
        run(100);
        assert(g_at == TITLE && !g_presses && !p3d_dev_song_hidden(201) && p3d_dev_select(0, 5) == -1 &&
               !p3d_dev_active() && !p3d_dev_skip_menu() && !p3d_dev_start_wanted());
        return 0;
    }
    run(30); // the file does not exist yet
    command(path, "play 218 perfect hard");
    run(400);
    assert(g_at == SONG && g_presses == 1 && g_starts == 1); // the title's press, no menu
    assert(g_started.song == 218 && g_started.perfect && g_started.difficulty == 2 && !g_started.set_modifiers);
    // From a menu before a song, with modifiers.
    go(DRESS);
    command(path, "play 205 nofail autoscratch");
    run(800);
    assert(g_at == SONG && g_starts == 2 && g_started.song == 205 && !g_started.perfect);
    assert(g_started.difficulty == 1 && g_started.set_modifiers && g_started.modifiers == 0x102);
    // A word it does not know starts nothing.
    go(LIST);
    command(path, "play 205 nofial");
    run(100);
    assert(g_at == LIST && g_starts == 2 && !p3d_dev_start_wanted());
    // Places.
    command(path, "open config menu");
    run(200);
    assert(g_at == CONFIG);
    command(path, "open main menu");
    run(200);
    assert(g_at == MENU);
    g_at = TITLE;
    command(path, "open song list");
    run(100);
    assert(g_at == LIST && !p3d_dev_skip_menu());
    go(SONG);
    int before = g_presses;
    run(50);
    assert(g_presses == before);
    command(path, "mash on");
    run(50);
    assert(g_presses > before + 5);
    command(path, "mash off");
    run(10);
    // Commands wait for screens; press, select and state.
    go(MENU);
    command(path, "wait main menu");
    command(path, "select 5");
    run(60);
    assert(g_cursor == 5);
    command(path, "state");
    before = g_presses;
    command(path, "press down 6");
    run(40);
    assert(g_presses == before + 1);
    before = g_presses;
    command(path, "tap down 700");
    run(60);
    assert(g_presses > before + 1 && g_presses < before + 5);
    // A finger's tap is one touch, given up again.
    command(path, "touch 240 405");
    run(30);
    assert(!g_fingers && g_taps == 1 && g_finger_x > 239 && g_finger_x < 241 && g_finger_y > 404 && g_finger_y < 406);
    command(path, "touch 240");
    run(30);
    assert(g_taps == 1);
    command(path, "without 810");
    run(30);
    assert(g_left_out == 0x810);
    command(path, "without smaa");
    run(30);
    assert(g_left_out == 0x810);
    command(path, "without 0");
    run(30);
    assert(!g_left_out);
    command(path, "menus p5");
    run(30);
    assert(g_config.effective.menu_look == PS4_MENU_LOOK_P5);
    command(path, "menus p3");
    run(30);
    assert(g_config.effective.menu_look == PS4_MENU_LOOK_P3);
    command(path, "menus p4");
    run(30);
    assert(g_config.effective.menu_look == PS4_MENU_LOOK_P3);
    // A stick is held for so many updates, then where the pad has it.
    command(path, "stick right -100 50 20");
    int held = 0;
    for (int i = 0; i < 60; i++) {
        uint8_t x = 1, y = 2; // -100 is 1 as well
        run(1);
        p3d_dev_stick(0, &x, &y);
        assert(x == 1 && y == 2);
        p3d_dev_stick(1, &x, &y);
        if (y != 2) assert(x == 1 && y == 65), held++;
    }
    assert(held == 20 || held == 21);
    command(path, "stick up 0 0");
    run(20);
    // A failure drops what follows.
    command(path, "wait song list 200");
    command(path, "press cross");
    run(60);
    assert(g_at == MENU);
    command(path, "nonsense");
    command(path, "select 99");
    run(300);
    assert(g_cursor == 5);
    // A new save: the event is ended, the tutorial declined and the help closed.
    g_at = TITLE, g_new_save = 1;
    run(30);
    command(path, "open main menu");
    run(500);
    assert(g_at == MENU);
    // The progress tools wait for a save.
    command(path, "progress outfits");
    run(20);
    assert(g_action == -1);
    g_save = 1;
    run(5);
    assert(g_action == P3D_PROGRESS_OUTFITS);
    command(path, "progress nonsense");
    run(20);
    assert(g_action == P3D_PROGRESS_OUTFITS);
    puts("dev control: play, perfect play, modifiers, open, wait, select, press, new save, progress and failures passed");
    return 0;
}
