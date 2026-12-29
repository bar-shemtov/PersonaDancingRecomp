// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Checks for the per-title settings file (runtime core/ps4_config.c): defaults, parsing,
 * rejection of malformed files (which must not be overwritten), the save/load round trip,
 * environment precedence, and the default path (PS4_CONFIG_PATH, then the TITLE_ID folder).
 * param.sfo access is replaced by stubs returning a synthetic TITLE_ID; no game data is used.
 * Prints "PASS name" / "FAIL name: why" and "SUMMARY pass=N fail=M"; exits 1 on any failure.
 */
#include "ps4_config.h"
#include "ps4_sfo.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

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

/* --- param.sfo stubs: TITLE_ID comes from g_stub_title (NULL = no param.sfo) --- */
static const char *g_stub_title = "TEST00001";
bool ps4_sfo_load_file(Ps4SfoContext *sfo, const char *path) {
    (void)sfo;
    (void)path;
    return false;
}
bool ps4_sfo_find_and_load(Ps4SfoContext *sfo) {
    (void)sfo;
    return g_stub_title != NULL;
}
bool ps4_sfo_get_string(const Ps4SfoContext *sfo, const char *key, char *out, size_t size) {
    (void)sfo;
    if (strcmp(key, "TITLE_ID") != 0 || !g_stub_title) return false;
    snprintf(out, size, "%s", g_stub_title);
    return true;
}
void ps4_sfo_free(Ps4SfoContext *sfo) {
    (void)sfo;
}

/* --- injectable environment --- */
static const char *g_env[16][2];
static int g_env_count;
static void env_clear(void) {
    g_env_count = 0;
}
static void env_put(const char *name, const char *value) {
    g_env[g_env_count][0] = name;
    g_env[g_env_count][1] = value;
    g_env_count++;
}
static const char *fake_getenv(const char *name) {
    for (int i = 0; i < g_env_count; i++)
        if (!strcmp(g_env[i][0], name)) return g_env[i][1];
    return NULL;
}

static int same_input(const Ps4InputSettings *a, const Ps4InputSettings *b) {
    return !memcmp(&a->bindings, &b->bindings, sizeof(a->bindings)) && a->controller_mode == b->controller_mode &&
           !strcmp(a->controller_name, b->controller_name) && !strcmp(a->controller_category, b->controller_category);
}

static int same(const Ps4Settings *a, const Ps4Settings *b) {
    return a->is_ps4_pro == b->is_ps4_pro && a->show_fps_counter == b->show_fps_counter &&
           a->metal_hud == b->metal_hud && a->frame_rate_cap == b->frame_rate_cap &&
           a->render_height == b->render_height && a->fullscreen == b->fullscreen &&
           a->window_height == b->window_height && same_input(&a->input, &b->input) &&
           a->game_mouse == b->game_mouse && !strcmp(a->dlc_folder, b->dlc_folder) &&
           !strcmp(a->save_folder, b->save_folder) && !strcmp(a->other_game_folder, b->other_game_folder) &&
           !strcmp(a->other_dlc_folder, b->other_dlc_folder) &&
           !memcmp(a->persona4_folder, b->persona4_folder, sizeof a->persona4_folder) && a->scaling_filter == b->scaling_filter &&
           a->sharpness == b->sharpness && a->anisotropy == b->anisotropy && a->anti_aliasing == b->anti_aliasing &&
           a->game_anti_aliasing == b->game_anti_aliasing && a->depth_of_field == b->depth_of_field &&
           a->full_shadows == b->full_shadows &&
           a->pause_button == b->pause_button && a->touch_controls == b->touch_controls &&
           a->button_icons == b->button_icons && a->menu_look == b->menu_look;
}

static int src(const Ps4Settings *s, int device, int action, int slot) {
    return s->input.bindings.source[device][action][slot];
}

static void write_file(const char *path, const char *text) {
    FILE *f = fopen(path, "wb");
    if (!f) {
        perror(path);
        exit(2);
    }
    fputs(text, f);
    fclose(f);
}

static char *read_file(const char *path) {
    static char buf[16384];
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    return buf;
}

static void parse_checks(void) {
    Ps4Settings d, s;
    char err[256];
    ps4_config_defaults(&d);
    check("defaults", d.is_ps4_pro == 0 && d.show_fps_counter == 0 && d.metal_hud == 0 && d.frame_rate_cap == 60 &&
                          d.render_height == 0,
          "unexpected built-in defaults");

    s = d;
    check("empty text keeps defaults", ps4_config_parse("", &s, err, sizeof(err)) == 0 && same(&s, &d), err);

    s = d;
    int rc = ps4_config_parse("# comment\n[system]\nisPS4Pro = true  # trailing comment\n\n[display]\r\n"
                              "showFpsCounter=true\nmetalHud = false\nframeRateCap = 30\n",
                              &s, err, sizeof(err));
    check("full file parses", rc == 0 && s.is_ps4_pro == 1 && s.show_fps_counter == 1 && s.metal_hud == 0 &&
                                  s.frame_rate_cap == 30,
          err);

    s = d;
    rc = ps4_config_parse("[display]\nframeRateCap = 30\n", &s, err, sizeof(err));
    check("partial file keeps other defaults", rc == 0 && s.frame_rate_cap == 30 && s.metal_hud == 0, err);
    static const int caps[] = {30, 60, 120, 240};
    for (size_t i = 0; i < sizeof(caps) / sizeof(caps[0]); i++) {
        char text[64], what[64];
        snprintf(text, sizeof(text), "[display]\nframeRateCap = %d\n", caps[i]);
        snprintf(what, sizeof(what), "frameRateCap %d accepted", caps[i]);
        s = d;
        rc = ps4_config_parse(text, &s, err, sizeof(err));
        check(what, rc == 0 && s.frame_rate_cap == caps[i] && ps4_config_frame_rate_cap_valid(caps[i]), err);
    }
    check("frameRateCap validator rejects other rates",
          !ps4_config_frame_rate_cap_valid(0) && !ps4_config_frame_rate_cap_valid(90) &&
              !ps4_config_frame_rate_cap_valid(144) && !ps4_config_frame_rate_cap_valid(480),
          "validator");

    static const int heights[] = {0, 540, 720, 900, 1080, 1260, 1440, 1620, 1800, 1980, 2160};
    int heights_ok = 1;
    for (size_t i = 0; i < sizeof(heights) / sizeof(heights[0]); i++) {
        char line[64];
        snprintf(line, sizeof(line), "[display]\nrenderHeight = %d\n", heights[i]);
        s = d;
        heights_ok &= ps4_config_parse(line, &s, err, sizeof(err)) == 0 && s.render_height == heights[i] &&
                      s.is_ps4_pro == 0;
    }
    check("renderHeight accepts 0 and 540..2160 in steps of 180, independent of isPS4Pro", heights_ok, err);
    s = d;
    rc = ps4_config_parse("[system]\nisPS4Pro = true\n[display]\nrenderHeight = 1440\n", &s, err, sizeof(err));
    check("renderHeight with isPS4Pro: both kept", rc == 0 && s.is_ps4_pro == 1 && s.render_height == 1440, err);

    check("skipIntro defaults to off", d.skip_intro == 0, "default is not off");
    s = d;
    rc = ps4_config_parse("[system]\nskipIntro = true\n", &s, err, sizeof(err));
    check("skipIntro = true parses", rc == 0 && s.skip_intro == 1 && s.is_ps4_pro == 0, err);
    s = d;
    rc = ps4_config_parse("[display]\nskipIntro = true\n", &s, err, sizeof(err));
    check("skipIntro in [display] is rejected", rc != 0 && strstr(err, "unknown key 'display.skipIntro'"), err);
    s = d;
    s.skip_intro = 1;
    {
        char text[8192];
        Ps4Settings back = d;
        rc = ps4_config_format(&s, text, sizeof(text));
        check("skipIntro survives format and parse",
              rc >= 0 && ps4_config_parse(text, &back, err, sizeof(err)) == 0 && back.skip_intro == 1, err);
    }

    check("window defaults: fullscreen off, windowHeight 0 (default size)", d.fullscreen == 0 && d.window_height == 0,
          "default is not off/0");
    s = d;
    rc = ps4_config_parse("[display]\nfullscreen = true\nwindowHeight = 720\n", &s, err, sizeof(err));
    check("fullscreen = true and windowHeight = 720 parse", rc == 0 && s.fullscreen == 1 && s.window_height == 720, err);
    static const int window_heights[] = {0, 360, 540, 720, 900, 1080, 1440, 2160, 4320};
    int window_heights_ok = 1;
    for (size_t i = 0; i < sizeof(window_heights) / sizeof(window_heights[0]); i++) {
        char line[64];
        snprintf(line, sizeof(line), "[display]\nwindowHeight = %d\n", window_heights[i]);
        s = d;
        window_heights_ok &= ps4_config_parse(line, &s, err, sizeof(err)) == 0 &&
                             s.window_height == window_heights[i] && s.fullscreen == 0 && s.render_height == 0;
    }
    check("windowHeight accepts 0 and 360..4320 in multiples of 9, independent of fullscreen and renderHeight",
          window_heights_ok, err);
    s = d;
    rc = ps4_config_parse("[display]\nfullscreen = false\n", &s, err, sizeof(err));
    check("fullscreen = false keeps the window size default", rc == 0 && s.fullscreen == 0 && s.window_height == 0,
          err);

    // Graphics options (decision 0007).
    check("graphics defaults: linear scaling, sharpness 8, the game's anisotropy, no anti-aliasing",
          d.scaling_filter == 0 && d.sharpness == 8 && d.anisotropy == 0 && d.anti_aliasing == 0 &&
              d.game_anti_aliasing == 1 && d.depth_of_field == 1 && d.full_shadows == 1, "wrong defaults");
    s = d;
    rc = ps4_config_parse("[display]\nscalingFilter = 1\nsharpness = 0\nanisotropicFiltering = 16\nantiAliasing = 1\n",
                          &s, err, sizeof(err));
    check("graphics options parse", rc == 0 && s.scaling_filter == 1 && s.sharpness == 0 && s.anisotropy == 16 &&
          s.anti_aliasing == 1 && s.render_height == 0 && s.frame_rate_cap == d.frame_rate_cap, err);
    s = d;
    rc = ps4_config_parse("[display]\ngameAntiAliasing = false\ndepthOfField = false\nfullShadows = false\n", &s, err, sizeof(err));
    check("the game's own effects can be left out", rc == 0 && !s.game_anti_aliasing && !s.depth_of_field && !s.full_shadows, err);
    // Pause button during songs: "auto" (touch screens: iOS), "on", "off".
    check("pauseButton default is auto, which is off on macOS", d.pause_button == PS4_PAUSE_BUTTON_AUTO &&
          !ps4_config_pause_button_on(PS4_PAUSE_BUTTON_AUTO) && ps4_config_pause_button_on(PS4_PAUSE_BUTTON_ON) &&
          !ps4_config_pause_button_on(PS4_PAUSE_BUTTON_OFF), "wrong default or platform rule");
    {
        int ok = 1;
        static const char *const names[] = {"auto", "on", "off"};
        for (int i = 0; i < 3; i++) {
            char line[64];
            snprintf(line, sizeof(line), "[display]\npauseButton = \"%s\"\n", names[i]);
            s = d;
            s.pause_button = 99;
            if (ps4_config_parse(line, &s, err, sizeof(err)) != 0 || s.pause_button != i) ok = 0;
        }
        check("pauseButton parses \"auto\", \"on\" and \"off\"", ok, err);
    }
    check("touchControls and buttonIcons default to automatic",
          d.touch_controls == PS4_TOUCH_CONTROLS_AUTO && d.button_icons == PS4_BUTTON_ICONS_AUTO, "wrong default");
    s = d;
    check("touchControls and buttonIcons parse",
          ps4_config_parse("[display]\ntouchControls = \"on\"\nbuttonIcons = \"ds4\"\n", &s, err, sizeof(err)) == 0 &&
              s.touch_controls == PS4_TOUCH_CONTROLS_ON && s.button_icons == PS4_BUTTON_ICONS_DS4,
          err);
    s = d;
    check("buttonIcons parses \"xbox\"",
          ps4_config_parse("[display]\nbuttonIcons = \"xbox\"\n", &s, err, sizeof(err)) == 0 &&
              s.button_icons == PS4_BUTTON_ICONS_XBOX,
          err);
    s = d;
    check("menuLook defaults to automatic and parses \"p3\"",
          d.menu_look == PS4_MENU_LOOK_AUTO &&
              ps4_config_parse("[display]\nmenuLook = \"p3\"\n", &s, err, sizeof(err)) == 0 &&
              s.menu_look == PS4_MENU_LOOK_P3,
          err);
    static const int aniso_ok[] = {0, 2, 4, 8, 16};
    int aniso_all = 1;
    for (size_t i = 0; i < sizeof(aniso_ok) / sizeof(aniso_ok[0]); i++) {
        char line[64];
        snprintf(line, sizeof(line), "[display]\nanisotropicFiltering = %d\n", aniso_ok[i]);
        s = d;
        aniso_all &= ps4_config_parse(line, &s, err, sizeof(err)) == 0 && s.anisotropy == aniso_ok[i];
    }
    check("anisotropicFiltering accepts 0, 2, 4, 8 and 16", aniso_all, err);
    s = d;
    rc = ps4_config_parse("[display]\nsharpness = 10\n", &s, err, sizeof(err));
    check("sharpness 10 parses", rc == 0 && s.sharpness == 10, err);

    static const struct {
        const char *name, *text, *expect;
    } bad[] = {
        {"unknown key", "[display]\nvsync = true\n", "line 2: unknown key 'display.vsync'"},
        {"key in wrong section", "[system]\nmetalHud = true\n", "unknown key 'system.metalHud'"},
        {"key outside a section", "metalHud = true\n", "unknown key 'metalHud'"},
        {"unknown section", "[audio]\n", "unknown section 'audio'"},
        {"bad bool", "[display]\nmetalHud = yes\n", "expected true or false"},
        {"cap 144 rejected", "[display]\nframeRateCap = 144\n", "frameRateCap must be 30, 60, 120 or 240"},
        {"cap 90 rejected", "[display]\nframeRateCap = 90\n", "frameRateCap must be 30, 60, 120 or 240"},
        {"cap not a number", "[display]\nframeRateCap = fast\n", "frameRateCap must be 30, 60, 120 or 240"},
        {"negative cap", "[display]\nframeRateCap = -30\n", "frameRateCap must be 30, 60, 120 or 240"},
        {"renderHeight off the 180 grid", "[display]\nrenderHeight = 1000\n", "line 2: renderHeight must be 0 or 540..2160"},
        {"renderHeight below 540", "[display]\nrenderHeight = 360\n", "renderHeight must be 0 or 540..2160"},
        {"renderHeight above 2160", "[display]\nrenderHeight = 2340\n", "renderHeight must be 0 or 540..2160"},
        {"renderHeight as WxH", "[display]\nrenderHeight = 2560x1440\n", "renderHeight must be 0 or 540..2160"},
        {"renderHeight in [system]", "[system]\nrenderHeight = 1440\n", "unknown key 'system.renderHeight'"},
        {"windowHeight off the 9 grid", "[display]\nwindowHeight = 1000\n", "line 2: windowHeight must be 0 or 360..4320"},
        {"windowHeight below 360", "[display]\nwindowHeight = 351\n", "windowHeight must be 0 or 360..4320"},
        {"windowHeight above 4320", "[display]\nwindowHeight = 4329\n", "windowHeight must be 0 or 360..4320"},
        {"windowHeight as WxH", "[display]\nwindowHeight = 1280x720\n", "windowHeight must be 0 or 360..4320"},
        {"fullscreen not a bool", "[display]\nfullscreen = yes\n", "expected true or false"},
        {"scalingFilter 2", "[display]\nscalingFilter = 2\n", "line 2: scalingFilter must be 0 (linear) or 1 (FSR 1)"},
        {"scalingFilter as a name", "[display]\nscalingFilter = fsr\n", "scalingFilter must be 0 (linear) or 1"},
        {"sharpness above 10", "[display]\nsharpness = 11\n", "sharpness must be 0..10"},
        {"negative sharpness", "[display]\nsharpness = -1\n", "sharpness must be 0..10"},
        {"anisotropicFiltering 3", "[display]\nanisotropicFiltering = 3\n", "anisotropicFiltering must be 0, 2, 4, 8 or 16"},
        {"anisotropicFiltering 32", "[display]\nanisotropicFiltering = 32\n", "anisotropicFiltering must be 0, 2, 4, 8 or 16"},
        {"antiAliasing 2", "[display]\nantiAliasing = 2\n", "antiAliasing must be 0 (off) or 1 (FXAA)"},
        {"antiAliasing in [system]", "[system]\nantiAliasing = 1\n", "unknown key 'system.antiAliasing'"},
        {"depthOfField 0", "[display]\ndepthOfField = 0\n", "expected true or false"},
        {"duplicate scalingFilter", "[display]\nscalingFilter = 1\nscalingFilter = 0\n", "line 3: duplicate key"},
        {"pauseButton yes", "[display]\npauseButton = \"yes\"\n", "pauseButton must be \"auto\", \"on\" or \"off\", got 'yes'"},
        {"pauseButton as a bool", "[display]\npauseButton = true\n", "pauseButton must be \"auto\", \"on\" or \"off\""},
        {"pauseButton in [system]", "[system]\npauseButton = \"on\"\n", "unknown key 'system.pauseButton'"},
        {"duplicate pauseButton", "[display]\npauseButton = \"on\"\npauseButton = \"off\"\n", "line 3: duplicate key"},
        {"touchControls yes", "[display]\ntouchControls = \"yes\"\n", "touchControls must be \"auto\", \"on\" or \"off\", got 'yes'"},
        {"buttonIcons on", "[display]\nbuttonIcons = \"on\"\n", "buttonIcons must be \"auto\", \"ds4\" or \"xbox\", got 'on'"},
        {"menuLook of another game", "[display]\nmenuLook = \"p4\"\n", "menuLook must be \"auto\", \"p3\" or \"p5\", got 'p4'"},
        {"buttonIcons in [system]", "[system]\nbuttonIcons = \"ds4\"\n", "unknown key 'system.buttonIcons'"},
        {"fullscreen in [system]", "[system]\nfullscreen = true\n", "unknown key 'system.fullscreen'"},
        {"missing equals", "[display]\nmetalHud\n", "expected key = value"},
        {"broken header", "[display\n", "malformed section header"},
        {"duplicate key", "[display]\nmetalHud = true\nmetalHud = false\n", "line 3: duplicate key"},
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        s = d;
        err[0] = '\0';
        rc = ps4_config_parse(bad[i].text, &s, err, sizeof(err));
        char why[400];
        snprintf(why, sizeof(why), "rc=%d err='%s', expected '%s'", rc, err, bad[i].expect);
        check(bad[i].name, rc == -1 && strstr(err, bad[i].expect) && same(&s, &d), why);
    }

    char text[16384];
    Ps4Settings all = d;
    all.is_ps4_pro = 1;
    all.show_fps_counter = 1;
    all.metal_hud = 1;
    all.frame_rate_cap = 30;
    all.render_height = 1440;
    all.fullscreen = 1;
    all.window_height = 900;
    all.scaling_filter = 1;
    all.sharpness = 3;
    all.anisotropy = 8;
    all.anti_aliasing = 1;
    all.game_anti_aliasing = all.depth_of_field = all.full_shadows = 0;
    all.pause_button = PS4_PAUSE_BUTTON_ON;
    all.touch_controls = PS4_TOUCH_CONTROLS_OFF;
    all.button_icons = PS4_BUTTON_ICONS_DS4;
    all.menu_look = PS4_MENU_LOOK_P5;
    s = d;
    rc = ps4_config_format(&all, text, sizeof(text)) > 0 ? ps4_config_parse(text, &s, err, sizeof(err)) : -2;
    check("format/parse round trip", rc == 0 && same(&s, &all) && strstr(text, "renderHeight = 1440\n"), err);
    check("format writes fullscreen and windowHeight in [display]",
          strstr(text, "fullscreen = true\n") && strstr(text, "windowHeight = 900\n"), "keys missing from the text");
    check("format writes the graphics options in [display]",
          strstr(text, "scalingFilter = 1\n") && strstr(text, "sharpness = 3\n") &&
              strstr(text, "anisotropicFiltering = 8\n") && strstr(text, "antiAliasing = 1\n") &&
              strstr(text, "[display]") < strstr(text, "scalingFilter") && strstr(text, "scalingFilter") < strstr(text, "[dlc]"),
          "keys missing from the text or outside [display]");
    check("format writes pauseButton in [display]",
          strstr(text, "pauseButton = \"on\"\n") && strstr(text, "pauseButton") < strstr(text, "[dlc]"),
          "pauseButton missing from the text or outside [display]");
    check("format writes touchControls and buttonIcons in [display]",
          strstr(text, "touchControls = \"off\"\n") && strstr(text, "buttonIcons = \"ds4\"\n") &&
              strstr(text, "buttonIcons") < strstr(text, "[dlc]"),
          "keys missing from the text or outside [display]");
    check("format reports a short buffer", ps4_config_format(&all, text, 16) == -1, "no -1 for a 16-byte buffer");
}

static void input_checks(void) {
    Ps4Settings d, s;
    char err[256];
    ps4_config_defaults(&d);
    check("input defaults: keyboard Cross = Space, Return, K, Z; pad Cross = A; controller auto",
          src(&d, PS4_INPUT_KEYBOARD, PS4_ACT_CROSS, 0) == 49 && src(&d, PS4_INPUT_KEYBOARD, PS4_ACT_CROSS, 1) == 36 &&
              src(&d, PS4_INPUT_KEYBOARD, PS4_ACT_CROSS, 2) == 40 && src(&d, PS4_INPUT_KEYBOARD, PS4_ACT_CROSS, 3) == 6 &&
              src(&d, PS4_INPUT_PAD, PS4_ACT_CROSS, 0) == PS4_PAD_A && src(&d, PS4_INPUT_PAD, PS4_ACT_CROSS, 1) == -1 &&
              d.input.controller_mode == PS4_CONTROLLER_AUTO && !d.input.controller_name[0],
          "unexpected input defaults");
    int every_action_bound = 1;
    for (int dev = 0; dev < PS4_INPUT_DEVICE_COUNT; dev++)
        for (int a = 0; a < PS4_ACT_COUNT; a++) every_action_bound &= src(&d, dev, a, 0) >= 0;
    check("every PS4 input has a default binding on both devices", every_action_bound, "an action is unbound");

    s = d;
    int rc = ps4_config_parse("[input]\ncontroller = \"device\"\n"
                              "controllerName = \"Pad \\\"#1\\\" \\\\ x\"  # comment after a string with #\n"
                              "controllerCategory = \"DualSense\"\n"
                              "[input.keyboard]\ncross = [\"J\"]\ncircle = []\nl2 = [ \"LeftShift\" , \"Keypad5\" ]\n"
                              "[input.pad]\ncross = [\"B\", \"Touchpad\"]\nrightStickUp = [\"LeftTrigger\"]\n",
                              &s, err, sizeof(err));
    check("input section parses (strings, escapes, '#' in a string, lists, empty list)",
          rc == 0 && s.input.controller_mode == PS4_CONTROLLER_DEVICE &&
              !strcmp(s.input.controller_name, "Pad \"#1\" \\ x") && !strcmp(s.input.controller_category, "DualSense") &&
              src(&s, PS4_INPUT_KEYBOARD, PS4_ACT_CROSS, 0) == 38 && src(&s, PS4_INPUT_KEYBOARD, PS4_ACT_CROSS, 1) == -1 &&
              src(&s, PS4_INPUT_KEYBOARD, PS4_ACT_CIRCLE, 0) == -1 && src(&s, PS4_INPUT_KEYBOARD, PS4_ACT_L2, 0) == 56 &&
              src(&s, PS4_INPUT_KEYBOARD, PS4_ACT_L2, 1) == 87 && src(&s, PS4_INPUT_PAD, PS4_ACT_CROSS, 0) == PS4_PAD_B &&
              src(&s, PS4_INPUT_PAD, PS4_ACT_CROSS, 1) == PS4_PAD_TOUCHPAD &&
              src(&s, PS4_INPUT_PAD, PS4_ACT_RSTICK_UP, 0) == PS4_PAD_LEFT_TRIGGER,
          err);
    check("input actions absent from the file keep their defaults",
          rc == 0 && !memcmp(s.input.bindings.source[0][PS4_ACT_SQUARE], d.input.bindings.source[0][PS4_ACT_SQUARE],
                             sizeof(d.input.bindings.source[0][0])) &&
              !memcmp(s.input.bindings.source[1][PS4_ACT_CIRCLE], d.input.bindings.source[1][PS4_ACT_CIRCLE],
                      sizeof(d.input.bindings.source[1][0])),
          "a default changed");

    static const struct {
        const char *name, *text, *expect;
    } bad[] = {
        {"unknown key name", "[input.keyboard]\ncross = [\"Space\", \"Hyper\"]\n", "line 2: unknown key name 'Hyper'"},
        {"reserved key Escape", "[input.keyboard]\noptions = [\"Escape\"]\n", "reserved key"},
        {"reserved key F1", "[input.keyboard]\noptions = [\"F1\"]\n", "reserved key"},
        {"unknown pad input", "[input.pad]\ncross = [\"Space\"]\n", "unknown controller input name 'Space'"},
        {"five sources", "[input.keyboard]\ncross = [\"A\", \"B\", \"C\", \"D\", \"E\"]\n", "more than 4 sources"},
        {"source listed twice", "[input.pad]\ncross = [\"A\", \"A\"]\n", "source listed twice 'A'"},
        {"unknown action", "[input.pad]\nshare = [\"A\"]\n", "unknown key 'input.pad.share'"},
        {"duplicate action", "[input.pad]\ncross = [\"A\"]\ncross = [\"B\"]\n", "line 3: duplicate key 'cross'"},
        {"duplicate section", "[input.pad]\n[input.pad]\n", "duplicate section"},
        {"not a list", "[input.pad]\ncross = \"A\"\n", "expected a list"},
        {"unclosed list", "[input.pad]\ncross = [\"A\"\n", "expected ']' at the end"},
        {"text after list", "[input.pad]\ncross = [\"A\"] x\n", "expected ']' at the end"},
        {"unterminated string", "[input.pad]\ncross = [\"A]\n", "unterminated string"},
        {"bad escape", "[input]\ncontrollerName = \"a\\nb\"\n", "unsupported escape"},
        {"bad controller mode", "[input]\ncontroller = \"first\"\n", "controller must be"},
        {"controller not a string", "[input]\ncontroller = auto\n", "expected a \"string\""},
        {"unknown input key", "[input]\nrumble = true\n", "unknown key 'input.rumble'"},
        {"mouse not a bool", "[input]\nmouse = 1\n", "expected true or false, got '1'"},
        {"mouse as a string", "[input]\nmouse = \"true\"\n", "expected true or false"},
        {"duplicate mouse", "[input]\nmouse = true\nmouse = false\n", "line 3: duplicate key 'mouse'"},
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        s = d;
        err[0] = '\0';
        rc = ps4_config_parse(bad[i].text, &s, err, sizeof(err));
        char why[400];
        snprintf(why, sizeof(why), "rc=%d err='%s', expected '%s'", rc, err, bad[i].expect);
        check(bad[i].name, rc == -1 && strstr(err, bad[i].expect) && same(&s, &d), why);
    }

    // Every action on both devices changed, then format -> parse.
    Ps4Settings all = d;
    for (int a = 0; a < PS4_ACT_COUNT; a++) {
        ps4_input_clear(&all.input.bindings, PS4_INPUT_KEYBOARD, a);
        ps4_input_bind(&all.input.bindings, PS4_INPUT_PAD, a, (a + 3) % PS4_PAD_ELEM_COUNT, 0);
    }
    ps4_input_bind(&all.input.bindings, PS4_INPUT_KEYBOARD, PS4_ACT_CROSS, 38, 0);
    ps4_input_bind(&all.input.bindings, PS4_INPUT_KEYBOARD, PS4_ACT_CROSS, 87, 1);
    ps4_input_bind(&all.input.bindings, PS4_INPUT_KEYBOARD, PS4_ACT_RSTICK_LEFT, 61, 0);
    all.input.controller_mode = PS4_CONTROLLER_DEVICE;
    snprintf(all.input.controller_name, sizeof(all.input.controller_name), "DualSense \"Edge\" \\ #2");
    snprintf(all.input.controller_category, sizeof(all.input.controller_category), "DualSense");
    char text[16384];
    s = d;
    rc = ps4_config_format(&all, text, sizeof(text)) > 0 ? ps4_config_parse(text, &s, err, sizeof(err)) : -2;
    check("bindings format/parse round trip (every action, both devices, empty lists, quoted name)",
          rc == 0 && same(&s, &all), rc == -2 ? "format failed" : err);
    all.input.controller_mode = PS4_CONTROLLER_KEYBOARD;
    s = d;
    rc = ps4_config_format(&all, text, sizeof(text)) > 0 ? ps4_config_parse(text, &s, err, sizeof(err)) : -2;
    check("controller = keyboard round trip", rc == 0 && s.input.controller_mode == PS4_CONTROLLER_KEYBOARD, err);

    check("[input] mouse defaults to true", d.game_mouse == 1, "default is not 1");
    s = d;
    rc = ps4_config_parse("[input]\nmouse = false  # off\n", &s, err, sizeof(err));
    check("[input] mouse = false parses (other input settings kept)",
          rc == 0 && s.game_mouse == 0 && same_input(&s.input, &d.input), err);
    all = d;
    all.game_mouse = 0;
    s = d;
    rc = ps4_config_format(&all, text, sizeof(text)) > 0 ? ps4_config_parse(text, &s, err, sizeof(err)) : -2;
    check("mouse = false format/parse round trip", rc == 0 && s.game_mouse == 0 && same(&s, &all),
          rc == -2 ? "format failed" : err);

}

static void env_checks(void) {
    Ps4Settings base, s;
    ps4_config_defaults(&base);
    char names[PS4_SETTING_COUNT][32];

    env_clear();
    s = base;
    check("no environment: no overrides", ps4_config_apply_env(&s, fake_getenv, names) == 0 && same(&s, &base),
          "unexpected override");

    env_clear();
    env_put("PS4_NEO_MODE", "1");
    env_put("PS4_PERF_OVERLAY", "1");
    env_put("PS4_METAL_HUD", "0");
    env_put("PS4_FRAME_RATE_CAP", "30");
    env_put("PS4_RENDER_HEIGHT", "900");
    s = base;
    unsigned mask = ps4_config_apply_env(&s, fake_getenv, names);
    check("every override applies",
          mask == 0x1f && s.is_ps4_pro == 1 && s.show_fps_counter == 1 && s.metal_hud == 0 && s.frame_rate_cap == 30 &&
              s.render_height == 900 && !strcmp(names[2], "PS4_METAL_HUD") && !strcmp(names[3], "PS4_FRAME_RATE_CAP") &&
              !strcmp(names[4], "PS4_RENDER_HEIGHT"),
          "values, mask or names wrong");

    env_clear();
    env_put("MTL_HUD_ENABLED", "0");
    s = base;
    mask = ps4_config_apply_env(&s, fake_getenv, names);
    check("explicit MTL_HUD_ENABLED=0 turns the HUD off",
          mask == PS4_SETTING_METAL_HUD && s.metal_hud == 0 && !strcmp(names[2], "MTL_HUD_ENABLED"), "not applied");

    env_clear();
    env_put("MTL_HUD_ENABLED", "1");
    env_put("PS4_METAL_HUD", "0");
    s = base;
    mask = ps4_config_apply_env(&s, fake_getenv, names);
    check("PS4_METAL_HUD wins over MTL_HUD_ENABLED", s.metal_hud == 0 && !strcmp(names[2], "PS4_METAL_HUD"),
          "MTL_HUD_ENABLED won");

    env_clear();
    env_put("PS4_PERF_OVERLAY", "yes");
    env_put("PS4_FRAME_RATE_CAP", "144");
    env_put("PS4_RENDER_HEIGHT", "1000");
    s = base;
    mask = ps4_config_apply_env(&s, fake_getenv, names);
    check("malformed environment values are ignored", mask == 0 && same(&s, &base), "a malformed value applied");
    static const char *const env_caps[] = {"120", "240"};
    for (size_t i = 0; i < sizeof(env_caps) / sizeof(env_caps[0]); i++) {
        env_clear();
        env_put("PS4_FRAME_RATE_CAP", env_caps[i]);
        s = base;
        mask = ps4_config_apply_env(&s, fake_getenv, names);
        check("PS4_FRAME_RATE_CAP 120 / 240 applied",
              mask == PS4_SETTING_FRAME_RATE_CAP && s.frame_rate_cap == atoi(env_caps[i]), env_caps[i]);
    }
    static const char *const bad_heights[] = {"", "1440p", " 1440", "-540", "2560x1440", "99999999999999999999"};
    int ignored = 1;
    for (size_t i = 0; i < sizeof(bad_heights) / sizeof(bad_heights[0]); i++) {
        env_clear();
        env_put("PS4_RENDER_HEIGHT", bad_heights[i]);
        s = base;
        ignored &= ps4_config_apply_env(&s, fake_getenv, names) == 0 && s.render_height == 0;
    }
    check("malformed PS4_RENDER_HEIGHT values are ignored", ignored, "a malformed height applied");
    env_clear();
    env_put("PS4_RENDER_HEIGHT", "0");
    s = base;
    s.render_height = 1440;
    mask = ps4_config_apply_env(&s, fake_getenv, names);
    check("PS4_RENDER_HEIGHT=0 restores the game's choice", mask == PS4_SETTING_RENDER_HEIGHT && s.render_height == 0,
          "not applied");

    env_clear();
    env_put("PS4_FULLSCREEN", "1");
    env_put("PS4_WINDOW_HEIGHT", "720");
    s = base;
    mask = ps4_config_apply_env(&s, fake_getenv, names);
    check("PS4_FULLSCREEN and PS4_WINDOW_HEIGHT apply, named for the menu",
          mask == (PS4_SETTING_FULLSCREEN | PS4_SETTING_WINDOW_HEIGHT) && s.fullscreen == 1 && s.window_height == 720 &&
              !strcmp(names[7], "PS4_FULLSCREEN") && !strcmp(names[8], "PS4_WINDOW_HEIGHT"),
          "values, mask or names wrong");

    env_clear();
    env_put("PS4_FULLSCREEN", "0");
    env_put("PS4_WINDOW_HEIGHT", "0");
    s = base;
    s.fullscreen = 1;
    s.window_height = 1440;
    mask = ps4_config_apply_env(&s, fake_getenv, names);
    check("PS4_FULLSCREEN=0 and PS4_WINDOW_HEIGHT=0 override the file values",
          mask == (PS4_SETTING_FULLSCREEN | PS4_SETTING_WINDOW_HEIGHT) && s.fullscreen == 0 && s.window_height == 0,
          "not applied");

    static const char *const bad_fullscreen[] = {"yes", "true", "2", ""};
    static const char *const bad_window[] = {"", "1000", "351", "4329", "720p", "-720", " 720", "99999999999999999999"};
    int env_ignored = 1;
    for (size_t i = 0; i < sizeof(bad_fullscreen) / sizeof(bad_fullscreen[0]); i++) {
        env_clear();
        env_put("PS4_FULLSCREEN", bad_fullscreen[i]);
        s = base;
        env_ignored &= ps4_config_apply_env(&s, fake_getenv, names) == 0 && s.fullscreen == 0;
    }
    for (size_t i = 0; i < sizeof(bad_window) / sizeof(bad_window[0]); i++) {
        env_clear();
        env_put("PS4_WINDOW_HEIGHT", bad_window[i]);
        s = base;
        env_ignored &= ps4_config_apply_env(&s, fake_getenv, names) == 0 && s.window_height == 0;
    }
    check("malformed PS4_FULLSCREEN and PS4_WINDOW_HEIGHT values are ignored", env_ignored,
          "a malformed value applied");
}

static void file_checks(const char *dir) {
    char path[1024], err_path[1024];
    Ps4Config cfg;
    Ps4Settings d;
    ps4_config_defaults(&d);
    snprintf(path, sizeof(path), "%s/nested/CUSA00000/config.toml", dir);

    env_clear();
    int rc = ps4_config_load(&cfg, path, fake_getenv);
    check("missing file: defaults, not an error",
          rc == 0 && !cfg.file_found && !cfg.file_error && same(&cfg.file, &d) && same(&cfg.effective, &d),
          cfg.error);

    cfg.file.frame_rate_cap = 30;
    cfg.file.show_fps_counter = 1;
    ps4_input_bind(&cfg.file.input.bindings, PS4_INPUT_KEYBOARD, PS4_ACT_CROSS, 38, 0); // J
    ps4_input_clear(&cfg.file.input.bindings, PS4_INPUT_PAD, PS4_ACT_TOUCHPAD);
    cfg.file.input.controller_mode = PS4_CONTROLLER_DEVICE;
    snprintf(cfg.file.input.controller_name, sizeof(cfg.file.input.controller_name), "Xbox Wireless Controller");
    snprintf(cfg.file.input.controller_category, sizeof(cfg.file.input.controller_category), "Xbox One");
    rc = ps4_config_save(&cfg);
    struct stat st;
    check("save creates the directories and the file", rc == 0 && stat(path, &st) == 0, cfg.error);

    Ps4Config again;
    rc = ps4_config_load(&again, path, fake_getenv);
    check("save/load round trip (bindings and controller included)", rc == 0 && again.file_found && same(&again.file, &cfg.file) &&
                                      same(&again.effective, &cfg.file),
          again.error);

    env_put("PS4_FRAME_RATE_CAP", "60");
    env_put("PS4_PERF_OVERLAY", "0");
    rc = ps4_config_load(&again, path, fake_getenv);
    check("environment wins over the file",
          rc == 0 && again.file.frame_rate_cap == 30 && again.effective.frame_rate_cap == 60 &&
              again.file.show_fps_counter == 1 && again.effective.show_fps_counter == 0 &&
              again.env_mask == (PS4_SETTING_FRAME_RATE_CAP | PS4_SETTING_SHOW_FPS_COUNTER),
          "file or effective values wrong");
    check("launch values equal the effective values at load", same(&again.launch, &again.effective),
          "launch differs from effective");

    // Saving writes the file values, never the environment overrides.
    again.file.is_ps4_pro = 1;
    rc = ps4_config_save(&again);
    env_clear();
    Ps4Config third;
    ps4_config_load(&third, path, fake_getenv);
    check("save keeps file values, not overrides",
          rc == 0 && third.file.frame_rate_cap == 30 && third.file.show_fps_counter == 1 && third.file.is_ps4_pro == 1,
          "an environment value was saved");

    char tmp_glob[1100];
    snprintf(tmp_glob, sizeof(tmp_glob), "%s/nested/CUSA00000/config.toml.tmp-%d", dir, (int)getpid());
    check("no temporary file left", access(tmp_glob, F_OK) != 0, tmp_glob);

    snprintf(err_path, sizeof(err_path), "%s/bad.toml", dir);
    const char *bad_text = "[display]\nframeRateCap = 480\n";
    write_file(err_path, bad_text);
    Ps4Config bad;
    rc = ps4_config_load(&bad, err_path, fake_getenv);
    check("malformed file: error with path and line, defaults in effect",
          rc == -1 && bad.file_error && strstr(bad.error, "bad.toml: line 2") && same(&bad.effective, &d), bad.error);
    bad.file.metal_hud = 0;
    rc = ps4_config_save(&bad);
    const char *after = read_file(err_path);
    check("malformed file is not overwritten", rc == -1 && after && !strcmp(after, bad_text), "file changed");
}

static void path_checks(void) {
    char path[1024];
    env_clear();
    env_put("PS4_CONFIG_PATH", "/tmp/x/explicit.toml");
    env_put("HOME", "/Users/someone");
    check("PS4_CONFIG_PATH wins",
          ps4_config_default_path(path, sizeof(path), fake_getenv) == 0 && !strcmp(path, "/tmp/x/explicit.toml"), path);

    env_clear();
    env_put("HOME", "/Users/someone");
    g_stub_title = "TEST00001";
    check("per-title default path",
          ps4_config_default_path(path, sizeof(path), fake_getenv) == 0 &&
              !strcmp(path, "/Users/someone/Library/Application Support/PS4Recomp/TEST00001/config.toml"),
          path);

    g_stub_title = "../evil";
    check("unsafe TITLE_ID falls back to default folder",
          ps4_config_default_path(path, sizeof(path), fake_getenv) == 0 &&
              !strcmp(path, "/Users/someone/Library/Application Support/PS4Recomp/default/config.toml"),
          path);

    g_stub_title = NULL;
    check("no param.sfo uses the default folder",
          ps4_config_default_path(path, sizeof(path), fake_getenv) == 0 && strstr(path, "/PS4Recomp/default/"), path);
    g_stub_title = "TEST00001";
}

/* --- [dlc] folder: parse, format, environment, resolution (ps4_config_dlc_folder) and folder creation --- */
static void write_text_file(const char *path, const char *text_value) {
    char dir[1024];
    snprintf(dir, sizeof(dir), "%s", path);
    char *slash = strrchr(dir, '/');
    if (slash) {
        *slash = '\0';
        if (ps4_config_make_dirs(dir) != 0) {
            perror(dir);
            exit(2);
        }
    }
    write_file(path, text_value);
}

static int resolve_dlc(const char *config_path, const char *file_text, Ps4GetenvFn get, char *out, size_t size,
                       Ps4DlcFolderSource *source) {
    Ps4Config cfg;
    if (file_text) write_text_file(config_path, file_text);
    ps4_config_load(&cfg, config_path, get);
    *source = (Ps4DlcFolderSource)-1;
    return ps4_config_dlc_folder(&cfg, get, out, size, source);
}

static void dlc_checks(const char *dir) {
    Ps4Settings s, d;
    char err[256], text[8192], out[1024], config_path[1024], cwd[1024], expect[1200];
    ps4_config_defaults(&d);
    check("dlc folder defaults to empty (the default folder)", d.dlc_folder[0] == '\0', d.dlc_folder);

    s = d;
    int rc = ps4_config_parse("[dlc]\nfolder = \"/Volumes/DLC/p3d # set\"\n", &s, err, sizeof(err));
    check("[dlc] folder parses (a quoted '#' is not a comment)",
          rc == 0 && !strcmp(s.dlc_folder, "/Volumes/DLC/p3d # set"), err);

    s = d;
    rc = ps4_config_parse("[dlc]\nfolder = \"\"\n", &s, err, sizeof(err));
    check("[dlc] folder = \"\" keeps the default folder", rc == 0 && s.dlc_folder[0] == '\0', err);

    struct {
        const char *name;
        const char *text;
        const char *expect;
    } bad[] = {
        {"unknown [dlc] key rejected", "[dlc]\nname = \"x\"\n", "unknown key 'dlc.name'"},
        {"[dlc] folder must be a string", "[dlc]\nfolder = 3\n", "expected a \"string\""},
        {"duplicate [dlc] folder rejected", "[dlc]\nfolder = \"a\"\nfolder = \"b\"\n", "duplicate key"},
        {"duplicate [dlc] section rejected", "[dlc]\nfolder = \"a\"\n[dlc]\n", "duplicate section"},
        {"unterminated [dlc] folder rejected", "[dlc]\nfolder = \"abc\n", "unterminated string"},
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        s = d;
        rc = ps4_config_parse(bad[i].text, &s, err, sizeof(err));
        check(bad[i].name, rc == -1 && strstr(err, bad[i].expect) && same(&s, &d), err);
    }
    char longname[1100];
    memset(longname, 'a', sizeof(longname) - 1);
    longname[sizeof(longname) - 1] = '\0';
    snprintf(text, sizeof(text), "[dlc]\nfolder = \"%s\"\n", longname);
    s = d;
    rc = ps4_config_parse(text, &s, err, sizeof(err));
    check("[dlc] folder of 1100 bytes is rejected (limit 1023)", rc == -1 && strstr(err, "string too long") && same(&s, &d),
          err);

    s = d;
    snprintf(s.dlc_folder, sizeof(s.dlc_folder), "%s", "dlc \"quoted\" \\ folder");
    rc = ps4_config_format(&s, text, sizeof(text));
    Ps4Settings back = d;
    int rc2 = ps4_config_parse(text, &back, err, sizeof(err));
    check("[dlc] folder format/parse round trip (quotes and backslashes)",
          rc >= 0 && strstr(text, "folder = \"dlc \\\"quoted\\\" \\\\ folder\"") && rc2 == 0 &&
              !strcmp(back.dlc_folder, s.dlc_folder) && same(&back, &s),
          err);

    env_clear();
    env_put("PS4_ADDCONT_DIR", "/Volumes/Addons");
    char names[PS4_SETTING_COUNT][32];
    s = d;
    unsigned mask = ps4_config_apply_env(&s, fake_getenv, names);
    check("PS4_ADDCONT_DIR sets the DLC folder for the run and is named",
          mask == PS4_SETTING_DLC_FOLDER && !strcmp(s.dlc_folder, "/Volumes/Addons") &&
              !strcmp(names[5], "PS4_ADDCONT_DIR"),
          "environment value not applied");
    env_clear();
    env_put("PS4_ADDCONT_DIR", "");
    s = d;
    mask = ps4_config_apply_env(&s, fake_getenv, names);
    check("empty PS4_ADDCONT_DIR is ignored", mask == 0 && s.dlc_folder[0] == '\0', "empty value applied");

    /* Resolution: the folder the scan reads. Each case writes its own config.toml under dir. */
    snprintf(config_path, sizeof(config_path), "%s/res-default/config.toml", dir);
    env_clear();
    snprintf(expect, sizeof(expect), "%s/res-default/addcont", dir);
    Ps4DlcFolderSource src;
    rc = resolve_dlc(config_path, NULL, fake_getenv, out, sizeof(out), &src);
    check("no file: the default folder is addcont next to config.toml",
          rc == 0 && !strcmp(out, expect) && src == PS4_DLC_FOLDER_DEFAULT, out);

    snprintf(config_path, sizeof(config_path), "%s/res-rel/config.toml", dir);
    rc = resolve_dlc(config_path, "[dlc]\nfolder = \"dlc/mine\"\n", fake_getenv, out, sizeof(out), &src);
    snprintf(expect, sizeof(expect), "%s/res-rel/dlc/mine", dir);
    check("relative file folder resolves against the config file's folder",
          rc == 0 && !strcmp(out, expect) && src == PS4_DLC_FOLDER_FILE, out);

    env_put("HOME", "/Users/tester");
    snprintf(config_path, sizeof(config_path), "%s/res-tilde/config.toml", dir);
    rc = resolve_dlc(config_path, "[dlc]\nfolder = \"~/Music/DLC\"\n", fake_getenv, out, sizeof(out), &src);
    check("~ in the file folder is the home folder",
          rc == 0 && !strcmp(out, "/Users/tester/Music/DLC") && src == PS4_DLC_FOLDER_FILE, out);

    rc = resolve_dlc(config_path, "[dlc]\nfolder = \"~\"\n", fake_getenv, out, sizeof(out), &src);
    check("a lone ~ is the home folder", rc == 0 && !strcmp(out, "/Users/tester"), out);

    snprintf(config_path, sizeof(config_path), "%s/res-abs/config.toml", dir);
    rc = resolve_dlc(config_path, "[dlc]\nfolder = \"/abs/dlc\"\n", fake_getenv, out, sizeof(out), &src);
    check("absolute file folder is used as written", rc == 0 && !strcmp(out, "/abs/dlc"), out);

    snprintf(config_path, sizeof(config_path), "%s/res-env/config.toml", dir);
    env_put("PS4_ADDCONT_DIR", "/env/dlc");
    rc = resolve_dlc(config_path, "[dlc]\nfolder = \"rel\"\n", fake_getenv, out, sizeof(out), &src);
    check("PS4_ADDCONT_DIR overrides the file folder",
          rc == 0 && !strcmp(out, "/env/dlc") && src == PS4_DLC_FOLDER_ENV, out);

    env_clear();
    env_put("HOME", "/Users/tester");
    env_put("PS4_ADDCONT_DIR", "rel/env");
    if (getcwd(cwd, sizeof(cwd))) {
        rc = resolve_dlc(config_path, "[dlc]\nfolder = \"/from/file\"\n", fake_getenv, out, sizeof(out), &src);
        snprintf(expect, sizeof(expect), "%s/rel/env", cwd);
        check("relative PS4_ADDCONT_DIR resolves against the working directory",
              rc == 0 && !strcmp(out, expect) && src == PS4_DLC_FOLDER_ENV, out);
    } else {
        check("relative PS4_ADDCONT_DIR resolves against the working directory", 0, "getcwd failed");
    }

    env_clear();
    rc = resolve_dlc(config_path, "[dlc]\nfolder = \"~/x\"\n", fake_getenv, out, sizeof(out), &src);
    check("~ without HOME cannot be resolved", rc == -1, out);

    Ps4Config bare;
    ps4_config_load(&bare, "", fake_getenv);
    check("no config path: the default folder cannot be formed",
          ps4_config_dlc_folder(&bare, fake_getenv, out, sizeof(out), &src) == -1, out);

    snprintf(expect, sizeof(expect), "%s/made/a/b", dir);
    struct stat st;
    check("make_dirs creates missing parents and the folder",
          ps4_config_make_dirs(expect) == 0 && stat(expect, &st) == 0 && S_ISDIR(st.st_mode), expect);
    check("make_dirs on an existing folder succeeds", ps4_config_make_dirs(expect) == 0, expect);
}

/* --- [saves] folder: parse, format, PS4_SAVEDATA_DIR, resolution (ps4_config_save_folder) --- */
static int resolve_save(const char *config_path, const char *file_text, Ps4GetenvFn get, char *out, size_t size,
                        Ps4SaveFolderSource *source) {
    Ps4Config cfg;
    if (file_text) write_text_file(config_path, file_text);
    ps4_config_load(&cfg, config_path, get);
    *source = (Ps4SaveFolderSource)-1;
    return ps4_config_save_folder(&cfg, get, out, size, source);
}

static void save_checks(const char *dir) {
    Ps4Settings s, d;
    char err[256], out[1024], config_path[1024], cwd[1024], expect[1200];
    ps4_config_defaults(&d);
    check("saves folder defaults to empty (the default save root)", d.save_folder[0] == '\0', d.save_folder);

    s = d;
    int rc = ps4_config_parse("[saves]\nfolder = \"/Volumes/Saves # set\"\n", &s, err, sizeof(err));
    check("[saves] folder parses (a quoted '#' is not a comment, other settings kept)",
          rc == 0 && !strcmp(s.save_folder, "/Volumes/Saves # set") && s.frame_rate_cap == 60 && s.dlc_folder[0] == '\0',
          err);

    s = d;
    rc = ps4_config_parse("[saves]\nfolder = \"\"\n", &s, err, sizeof(err));
    check("[saves] folder = \"\" keeps the default save root", rc == 0 && s.save_folder[0] == '\0', err);

    struct {
        const char *name;
        const char *text;
        const char *expect;
    } bad[] = {
        {"unknown [saves] key rejected", "[saves]\nname = \"x\"\n", "unknown key 'saves.name'"},
        {"[saves] folder must be a string", "[saves]\nfolder = 3\n", "expected a \"string\""},
        {"duplicate [saves] folder rejected", "[saves]\nfolder = \"a\"\nfolder = \"b\"\n", "duplicate key"},
        {"duplicate [saves] section rejected", "[saves]\nfolder = \"a\"\n[saves]\n", "duplicate section"},
        {"unterminated [saves] folder rejected", "[saves]\nfolder = \"abc\n", "unterminated string"},
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        s = d;
        rc = ps4_config_parse(bad[i].text, &s, err, sizeof(err));
        check(bad[i].name, rc == -1 && strstr(err, bad[i].expect) && same(&s, &d), err);
    }

    snprintf(s.save_folder, sizeof(s.save_folder), "%s", "save \"quoted\" \\ root");
    char back_text[8192];
    int n = ps4_config_format(&s, back_text, sizeof(back_text));
    Ps4Settings back = d;
    int rc2 = n > 0 ? ps4_config_parse(back_text, &back, err, sizeof(err)) : -2;
    check("format writes [saves] and round-trips (quotes and backslashes)",
          n > 0 && strstr(back_text, "[saves]\n") && strstr(back_text, "folder = \"save \\\"quoted\\\" \\\\ root\"") &&
              rc2 == 0 && same(&back, &s),
          err);

    env_clear();
    env_put("PS4_SAVEDATA_DIR", "/env/saves");
    char names[PS4_SETTING_COUNT][32];
    s = d;
    unsigned mask = ps4_config_apply_env(&s, fake_getenv, names);
    check("PS4_SAVEDATA_DIR sets the save root for the run and is named",
          mask == PS4_SETTING_SAVE_FOLDER && !strcmp(s.save_folder, "/env/saves") &&
              !strcmp(names[6], "PS4_SAVEDATA_DIR"),
          "environment value not applied");
    env_clear();
    env_put("PS4_SAVEDATA_DIR", "");
    s = d;
    mask = ps4_config_apply_env(&s, fake_getenv, names);
    check("empty PS4_SAVEDATA_DIR is ignored", mask == 0 && s.save_folder[0] == '\0', "empty value applied");

    /* Resolution: the save root the runtime uses. Each case writes its own config.toml under dir. */
    snprintf(config_path, sizeof(config_path), "%s/sres-default/config.toml", dir);
    env_clear();
    env_put("HOME", "/Users/tester");
    Ps4SaveFolderSource src;
    rc = resolve_save(config_path, NULL, fake_getenv, out, sizeof(out), &src);
    check("no file: the save root is ~/Library/Application Support/PS4Recomp/saves",
          rc == 0 && !strcmp(out, "/Users/tester/Library/Application Support/PS4Recomp/saves") &&
              src == PS4_SAVE_FOLDER_DEFAULT,
          out);

    env_clear();
    rc = resolve_save(config_path, NULL, fake_getenv, out, sizeof(out), &src);
    check("no HOME and no setting: the save root is /tmp/PS4Recomp/saves (as before)",
          rc == 0 && !strcmp(out, "/tmp/PS4Recomp/saves") && src == PS4_SAVE_FOLDER_DEFAULT, out);
    env_put("HOME", "/Users/tester");

    rc = resolve_save(config_path, "[saves]\nfolder = \"saves/mine\"\n", fake_getenv, out, sizeof(out), &src);
    snprintf(expect, sizeof(expect), "%s/sres-default/saves/mine", dir);
    check("relative file save folder resolves against the config file's folder",
          rc == 0 && !strcmp(out, expect) && src == PS4_SAVE_FOLDER_FILE, out);

    rc = resolve_save(config_path, "[saves]\nfolder = \"~/Saves Backup\"\n", fake_getenv, out, sizeof(out), &src);
    check("~ in the file save folder is the home folder",
          rc == 0 && !strcmp(out, "/Users/tester/Saves Backup") && src == PS4_SAVE_FOLDER_FILE, out);

    rc = resolve_save(config_path, "[saves]\nfolder = \"~\"\n", fake_getenv, out, sizeof(out), &src);
    check("a lone ~ in the file save folder is the home folder", rc == 0 && !strcmp(out, "/Users/tester"), out);

    rc = resolve_save(config_path, "[saves]\nfolder = \"/abs/saves\"\n", fake_getenv, out, sizeof(out), &src);
    check("absolute file save folder is used as written", rc == 0 && !strcmp(out, "/abs/saves"), out);

    env_put("PS4_SAVEDATA_DIR", "/env/saves");
    rc = resolve_save(config_path, "[saves]\nfolder = \"rel\"\n", fake_getenv, out, sizeof(out), &src);
    check("PS4_SAVEDATA_DIR overrides the file save folder",
          rc == 0 && !strcmp(out, "/env/saves") && src == PS4_SAVE_FOLDER_ENV, out);

    env_clear();
    env_put("HOME", "/Users/tester");
    env_put("PS4_SAVEDATA_DIR", "rel/env-saves");
    if (getcwd(cwd, sizeof(cwd))) {
        rc = resolve_save(config_path, "[saves]\nfolder = \"/from/file\"\n", fake_getenv, out, sizeof(out), &src);
        snprintf(expect, sizeof(expect), "%s/rel/env-saves", cwd);
        check("relative PS4_SAVEDATA_DIR resolves against the working directory",
              rc == 0 && !strcmp(out, expect) && src == PS4_SAVE_FOLDER_ENV, out);
    } else {
        check("relative PS4_SAVEDATA_DIR resolves against the working directory", 0, "getcwd failed");
    }

    env_clear();
    rc = resolve_save(config_path, "[saves]\nfolder = \"~/x\"\n", fake_getenv, out, sizeof(out), &src);
    check("~ in the save folder without HOME cannot be resolved", rc == -1, out);

    Ps4Config bare;
    ps4_config_load(&bare, "", fake_getenv);
    env_clear();
    env_put("HOME", "/Users/tester");
    check("no config path: the default save root is still formed",
          ps4_config_save_folder(&bare, fake_getenv, out, sizeof(out), &src) == 0 &&
              !strcmp(out, "/Users/tester/Library/Application Support/PS4Recomp/saves"),
          out);
}

/* --- [otherGame] folder: parse, format, PS4_OTHER_GAME_DIR (ps4_config_other_game_folder) --- */
static void other_game_checks(const char *dir) {
    Ps4Settings s, d, back;
    Ps4Config cfg;
    char err[256], out[1024], path[1024], expect[1200], cwd[1024], text[8192];
    ps4_config_defaults(&d);
    check("other game folder defaults to none", d.other_game_folder[0] == '\0', d.other_game_folder);
    s = d;
    int rc = ps4_config_parse("[otherGame]\nname = \"x\"\n", &s, err, sizeof(err));
    check("unknown [otherGame] key rejected", rc == -1 && strstr(err, "unknown key 'otherGame.name'") && same(&s, &d), err);
    snprintf(s.other_game_folder, sizeof(s.other_game_folder), "%s", "games/\"P5D\"");
    snprintf(s.other_dlc_folder, sizeof(s.other_dlc_folder), "%s", "games/dlc");
    back = d;
    rc = ps4_config_format(&s, text, sizeof(text)) > 0 ? ps4_config_parse(text, &back, err, sizeof(err)) : -2;
    check("format writes [otherGame] and round-trips", rc == 0 && strstr(text, "[otherGame]\n") && same(&back, &s), err);

    snprintf(path, sizeof(path), "%s/other-game/config.toml", dir);
    env_clear();
    env_put("HOME", "/Users/tester");
    ps4_config_load(&cfg, path, fake_getenv);
    check("no file: no other game", ps4_config_other_game_folder(&cfg, fake_getenv, out, sizeof(out)) == 0, "set");
    write_text_file(path, "[otherGame]\nfolder = \"p5d\"\ndlcFolder = \"/dlc\"\n");
    ps4_config_load(&cfg, path, fake_getenv);
    snprintf(expect, sizeof(expect), "%s/other-game/p5d", dir);
    rc = ps4_config_other_game_folder(&cfg, fake_getenv, out, sizeof(out));
    check("relative other game folder resolves against the config file's folder", rc == 1 && !strcmp(out, expect), out);
    rc = ps4_config_other_dlc_folder(&cfg, fake_getenv, out, sizeof(out));
    check("the other game's DLC folder is a setting of its own", rc == 1 && !strcmp(out, "/dlc"), out);
    env_put("PS4_OTHER_GAME_DIR", "");
    rc = ps4_config_other_game_folder(&cfg, fake_getenv, out, sizeof(out));
    check("empty PS4_OTHER_GAME_DIR is ignored", rc == 1 && !strcmp(out, expect), out);
    env_clear();
    env_put("PS4_OTHER_GAME_DIR", "rel/p5d");
    rc = ps4_config_other_game_folder(&cfg, fake_getenv, out, sizeof(out));
    if (!getcwd(cwd, sizeof(cwd))) cwd[0] = '\0';
    snprintf(expect, sizeof(expect), "%s/rel/p5d", cwd);
    check("PS4_OTHER_GAME_DIR overrides the file and resolves against the working directory",
          rc == 1 && !strcmp(out, expect), out);
    env_clear();
    env_put("PS4_OTHER_GAME_DIR", "~/p5d");
    rc = ps4_config_other_game_folder(&cfg, fake_getenv, out, sizeof(out));
    check("~ in the other game folder without HOME cannot be resolved", rc == -1, out);
    env_clear();
}

/* --- [persona4]: its three folders --- */
static void persona4_checks(const char *dir) {
    Ps4Settings s, d, back;
    Ps4Config cfg;
    char err[256], out[1024], path[1024], expect[1200], text[8192];
    ps4_config_defaults(&d);
    s = d;
    int rc = ps4_config_parse("[persona4]\ndlc = \"x\"\n", &s, err, sizeof(err));
    check("unknown [persona4] key rejected", rc == -1 && strstr(err, "unknown key 'persona4.dlc'") && same(&s, &d), err);
    rc = ps4_config_parse("[persona4]\nfolder = \"a\"\nfolder = \"b\"\n", &s, err, sizeof(err));
    check("a second [persona4] folder rejected", rc == -1 && same(&s, &d), err);
    strcpy(s.persona4_folder[PS4_PERSONA4_GAME], "games/p4d");
    strcpy(s.persona4_folder[PS4_PERSONA4_DLC], "/dlc 4");
    strcpy(s.persona4_folder[PS4_PERSONA4_JAPANESE], "~/\"undub\"");
    back = d;
    rc = ps4_config_format(&s, text, sizeof(text)) > 0 ? ps4_config_parse(text, &back, err, sizeof(err)) : -2;
    check("format writes [persona4] and round-trips", rc == 0 && same(&back, &s), err);

    snprintf(path, sizeof(path), "%s/persona4/config.toml", dir);
    env_clear();
    env_put("HOME", "/Users/tester");
    ps4_config_load(&cfg, path, fake_getenv);
    check("no file: no Persona 4", ps4_config_persona4_folder(&cfg, fake_getenv, PS4_PERSONA4_GAME, out, sizeof(out)) == 0, "set");
    write_text_file(path, "[persona4]\nfolder = \"p4d\"\njapaneseFolder = \"~/undub\"\n");
    ps4_config_load(&cfg, path, fake_getenv);
    snprintf(expect, sizeof(expect), "%s/persona4/p4d", dir);
    rc = ps4_config_persona4_folder(&cfg, fake_getenv, PS4_PERSONA4_GAME, out, sizeof(out));
    check("relative Persona 4 folder resolves against the config file's folder", rc == 1 && !strcmp(out, expect), out);
    rc = ps4_config_persona4_folder(&cfg, fake_getenv, PS4_PERSONA4_JAPANESE, out, sizeof(out));
    check("its Japanese folder is a setting of its own", rc == 1 && !strcmp(out, "/Users/tester/undub"), out);
    check("its DLC folder stays unset", ps4_config_persona4_folder(&cfg, fake_getenv, PS4_PERSONA4_DLC, out, sizeof(out)) == 0, out);
    env_put("PS4_PERSONA4_DLC_DIR", "/dlc");
    rc = ps4_config_persona4_folder(&cfg, fake_getenv, PS4_PERSONA4_DLC, out, sizeof(out));
    check("PS4_PERSONA4_DLC_DIR sets it for one run", rc == 1 && !strcmp(out, "/dlc"), out);
    env_clear();
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s <empty scratch directory>\n", argv[0]);
        return 2;
    }
    parse_checks();
    input_checks();
    env_checks();
    file_checks(argv[1]);
    dlc_checks(argv[1]);
    save_checks(argv[1]);
    other_game_checks(argv[1]);
    persona4_checks(argv[1]);
    path_checks();
    printf("SUMMARY pass=%d fail=%d\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
