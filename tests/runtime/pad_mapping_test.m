// SPDX-License-Identifier: GPL-2.0-or-later
// Synthetic checks for PS4 pad remapping (libScePad/ps4_pad.m with core/ps4_input_map.c and
// core/ps4_config.c): host input -> binding table -> OrbisPadData, config-file bindings, raw
// PS4_PAD_SCRIPT steps (key.* / pad.*) versus logical steps, press-to-bind capture with conflict
// questions, timeout and cancel, and saving. Build and run: tests/runtime/pad_mapping_test.py
// (it writes the starting config.toml and sets PS4_CONFIG_PATH and PS4_PAD_SCRIPT).
//
// The pad module is included directly; gettimeofday is faked so the script/capture clock is
// controlled here. The config selects controller = "keyboard", so a physically connected
// controller does not influence the results; pad.* script steps still apply.
#include <libproc.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/proc_info.h>
#include <sys/time.h>
#include <unistd.h>

static uint64_t g_fake_ms = 0;
static double g_fake_base_us = 0.0;

static int pad_test_gettimeofday(struct timeval *tv, void *tz) {
  (void)tz;
  const double us = g_fake_base_us + (double)g_fake_ms * 1000.0;
  tv->tv_sec = (time_t)(us / 1e6);
  tv->tv_usec = (suseconds_t)(us - (double)tv->tv_sec * 1e6);
  return 0;
}

#define gettimeofday pad_test_gettimeofday
#include "../../local/ps4recomp-full/pkg/runtime/modules/libScePad/ps4_pad.m"
#include "ps4_sfo.h"
#undef gettimeofday

// ---- Stubs for the settings menu (ps4_settings_menu.m) and param.sfo (unused: PS4_CONFIG_PATH) ----
static int g_menu_open = 0;
static int g_menu_pad_calls = 0;
int ps4_settings_menu_is_open(void) { return g_menu_open; }
int ps4_settings_menu_filter_pad(uint32_t buttons, uint8_t lx, uint8_t ly) {
  (void)buttons;
  (void)lx;
  (void)ly;
  g_menu_pad_calls++;
  return g_menu_open;
}
bool ps4_sfo_load_file(Ps4SfoContext *sfo, const char *path) { (void)sfo; (void)path; return false; }
bool ps4_sfo_find_and_load(Ps4SfoContext *sfo) { (void)sfo; return false; }
bool ps4_sfo_get_string(const Ps4SfoContext *sfo, const char *key, char *out, size_t size) {
  (void)sfo; (void)key; (void)out; (void)size;
  return false;
}
void ps4_sfo_free(Ps4SfoContext *sfo) { (void)sfo; }

static int g_pass = 0, g_fail = 0;
static int32_t g_handle;

static void check(const char *name, int ok, const char *detail) {
  if (ok) {
    printf("PASS %s\n", name);
    g_pass++;
  } else {
    printf("FAIL %s: %s\n", name, detail);
    g_fail++;
  }
}

static OrbisPadData read_at(uint64_t ms) {
  g_fake_ms = ms;
  OrbisPadData d;
  if (scePadReadState(g_handle, &d) != 0) {
    fprintf(stderr, "FATAL scePadReadState failed\n");
    exit(2);
  }
  return d;
}

static void expect(const char *name, uint64_t ms, uint32_t buttons, int lx, int ly, int rx, int ry, int l2, int r2) {
  const OrbisPadData d = read_at(ms);
  char why[256];
  snprintf(why, sizeof(why), "at %llu ms got buttons 0x%x sticks %d,%d %d,%d l2 %d r2 %d; want 0x%x %d,%d %d,%d %d %d",
           (unsigned long long)ms, d.buttons, d.leftStick.x, d.leftStick.y, d.rightStick.x, d.rightStick.y,
           d.analogButtons.l2, d.analogButtons.r2, buttons, lx, ly, rx, ry, l2, r2);
  check(name, d.buttons == buttons && d.leftStick.x == lx && d.leftStick.y == ly && d.rightStick.x == rx &&
                  d.rightStick.y == ry && d.analogButtons.l2 == l2 && d.analogButtons.r2 == r2,
        why);
}

static void expect_buttons(const char *name, uint64_t ms, uint32_t buttons) {
  const OrbisPadData d = read_at(ms);
  char why[160];
  snprintf(why, sizeof(why), "at %llu ms got 0x%x want 0x%x", (unsigned long long)ms, d.buttons, buttons);
  check(name, d.buttons == buttons, why);
}

static const char *file_text(const char *path) {
  static char buf[65536];
  FILE *f = fopen(path, "rb");
  if (!f) return "";
  size_t n = fread(buf, 1, sizeof(buf) - 1, f);
  fclose(f);
  buf[n] = '\0';
  return buf;
}

static Ps4GpuControlsView g_view;

static void view(void) {
  ps4_pad_controls_view(&g_view, NULL);
}

int main(void) {
  struct proc_bsdinfo info;
  if (proc_pidinfo(getpid(), PROC_PIDTBSDINFO, 0, &info, sizeof(info)) != (int)sizeof(info)) {
    fprintf(stderr, "FAIL proc_pidinfo\n");
    return 1;
  }
  g_fake_base_us = (double)info.pbi_start_tvsec * 1e6 + (double)info.pbi_start_tvusec;
  const char *config_path = getenv("PS4_CONFIG_PATH");
  scePadInit();
  g_handle = scePadOpen(1, 0, 0, NULL);

  // The runner's config.toml: keyboard Cross = H only, Circle unbound; pad Cross = B, Circle = A,
  // left stick up also on RightTrigger (R2 keeps it too: a button and a stick direction may share).
  const uint32_t CROSS = ORBIS_PAD_BUTTON_CROSS, CIRCLE = ORBIS_PAD_BUTTON_CIRCLE;
  const uint32_t SQUARE = ORBIS_PAD_BUTTON_SQUARE, TRIANGLE = ORBIS_PAD_BUTTON_TRIANGLE;
  expect("neutral with no input", 0, 0, 128, 128, 128, 128, 0, 0);

  ps4_pad_handle_key(40, 1); // K: Cross by default, removed by the config
  expect_buttons("config removed K from Cross", 10, 0);
  ps4_pad_handle_key(40, 0);
  ps4_pad_handle_key(4, 1); // H: the config's Cross
  expect_buttons("config bound H to Cross", 20, CROSS);
  ps4_pad_handle_key(4, 0);
  ps4_pad_handle_key(37, 1); // L: Circle by default, the config leaves Circle unbound
  expect_buttons("config unbound Circle on the keyboard", 30, 0);
  ps4_pad_handle_key(37, 0);
  ps4_pad_handle_key(126, 1); // Up arrow: d-pad up and left stick up (defaults kept)
  expect("Up arrow = d-pad up + left stick up", 40, ORBIS_PAD_BUTTON_UP, 128, 0, 128, 128, 0, 0);
  ps4_pad_handle_key(126, 0);
  ps4_pad_handle_key(119, 1); // End: right stick right
  expect("End = right stick right", 50, 0, 128, 128, 255, 128, 0, 0);
  ps4_pad_handle_key(119, 0);
  ps4_pad_handle_modifier(56, 0x20102); // Left Shift down (device bit 0x2): L2, analog 255
  expect("Left Shift (modifier event) = L2 with analog 255", 60, ORBIS_PAD_BUTTON_L2, 128, 128, 128, 128, 255, 0);
  ps4_pad_handle_modifier(56, 0x100);
  ps4_pad_handle_modifier(60, 0x20104); // Right Shift: R2
  expect("Right Shift (modifier event) = R2", 70, ORBIS_PAD_BUTTON_R2, 128, 128, 128, 128, 0, 255);
  ps4_pad_handle_modifier(60, 0x100);
  expect("all keys released: neutral", 80, 0, 128, 128, 128, 128, 0, 0);
  // iOS scene resigns active / macOS window resigns key: held keys and modifiers are forgotten.
  ps4_pad_handle_key(126, 1);
  ps4_pad_handle_modifier(56, 0x20102); // Left Shift: L2
  ps4_pad_release_keys();
  expect("ps4_pad_release_keys forgets held keys and modifiers", 90, 0, 128, 128, 128, 128, 0, 0);

  // On-screen controls (iOS): added to the other sources; a tap or flick between two reads is seen once.
  ps4_pad_set_touch(CROSS | ORBIS_PAD_BUTTON_L2, 128, 128, 128, 128);
  expect("touch controls: held buttons, L2 analog full", 91, CROSS | ORBIS_PAD_BUTTON_L2, 128, 128, 128, 128, 255, 0);
  ps4_pad_set_touch(0, 128, 128, 128, 128);
  expect("touch controls: released", 92, 0, 128, 128, 128, 128, 0, 0);
  ps4_pad_set_touch(TRIANGLE, 128, 128, 128, 128);
  ps4_pad_set_touch(0, 128, 128, 128, 128);
  expect_buttons("touch controls: a tap between two reads is seen", 93, TRIANGLE);
  expect_buttons("touch controls: and only once", 94, 0);
  ps4_pad_set_touch(0, 255, 128, 128, 128);
  ps4_pad_set_touch(0, 128, 128, 128, 128);
  expect("touch controls: a flick between two reads is seen", 95, 0, 255, 128, 128, 128, 0, 0);
  expect("touch controls: then the stick is centred", 96, 0, 128, 128, 128, 128, 0, 0);
  ps4_pad_set_touch(0, 128, 128, 200, 1);
  expect("touch controls: a held right stick stays", 97, 0, 128, 128, 200, 1, 0, 0);
  expect("touch controls: and on the next read", 98, 0, 128, 128, 200, 1, 0, 0);
  ps4_pad_set_touch(SQUARE, 0, 0, 255, 255);
  ps4_pad_release_keys();
  expect("ps4_pad_release_keys lifts the touch controls too", 99, 0, 128, 128, 128, 128, 0, 0);

  // Script (runner): pad.B@1000+100, pad.A@2000+100, cross@3000+100, pad.RightTrigger@4000+100,
  // pad.LeftStickLeft@4500+100, key.H@4700+100, key.K@4800+100.
  expect_buttons("pad.B -> Cross through the config", 1000, CROSS);
  expect_buttons("pad.B released", 1100, 0);
  expect_buttons("pad.A -> Circle through the config", 2000, CIRCLE);
  expect_buttons("logical script cross bypasses the binding table", 3000, CROSS);
  expect("pad.RightTrigger -> R2 (analog) and left stick up", 4000, ORBIS_PAD_BUTTON_R2, 128, 0, 128, 128, 0, 255);
  expect("pad.LeftStickLeft -> left stick x = 0, no button", 4500, 0, 0, 128, 128, 128, 0, 0);
  expect_buttons("key.H -> Cross through the keyboard config", 4700, CROSS);
  expect_buttons("key.K -> nothing (removed by the config)", 4800, 0);

  // Press-to-bind with the menu open. Capture Triangle on the controller; pad.X (Square) arrives.
  g_menu_open = 1;
  read_at(5000);
  ps4_pad_controls_command(PS4GPU_CONTROLS_CAPTURE, PS4_ACT_TRIANGLE, PS4_INPUT_PAD, 0, NULL);
  view();
  check("capture shows in the view", g_view.capture_row == PS4_ACT_TRIANGLE && g_view.capture_device == PS4_INPUT_PAD &&
                                         g_view.capture_ms_left > 4000,
        "capture_row/device/ms_left wrong");
  const int menu_calls = g_menu_pad_calls;
  read_at(5100); // nothing held: armed
  OrbisPadData d = read_at(6000); // pad.X@6000+200 pressed: captured, conflicts with Square
  view();
  check("game input neutral and menu not fed during and right after a controller capture",
        d.buttons == 0 && d.leftStick.x == 128 && g_menu_pad_calls == menu_calls, "game saw input or menu was fed");
  check("captured pad.X conflicts with Square: question asked", g_view.question && g_view.capture_row == -1 &&
                                                                    strstr(g_view.question_text, "Square"),
        g_view.question_text);
  ps4_pad_controls_command(PS4GPU_CONTROLS_RESOLVE, 0, 0, 1, NULL); // move it here
  view();
  check("move: Triangle = Square-button, Square unbound on the controller",
        !g_view.question && !strcmp(g_view.rows[PS4_ACT_SQUARE].binding[PS4_INPUT_PAD], "(none)") &&
            !g_view.rows[PS4_ACT_TRIANGLE].conflict[PS4_INPUT_PAD],
        g_view.rows[PS4_ACT_TRIANGLE].binding[PS4_INPUT_PAD]);
  read_at(6300); // pad.X released: menu block ends
  g_menu_open = 0;
  expect_buttons("live effect: pad.X now gives Triangle", 6500, TRIANGLE); // pad.X@6500+100
  const char *text = file_text(config_path);
  check("saved: triangle = [\"X\"] and square = [] in [input.pad]",
        strstr(text, "[input.pad]") && strstr(strstr(text, "[input.pad]"), "triangle = [\"X\"]") &&
            strstr(strstr(text, "[input.pad]"), "square = []"),
        "config text lacks the new bindings");

  // Keyboard capture: Circle (keyboard) <- H, which Cross uses; keep both.
  g_menu_open = 1;
  ps4_pad_controls_command(PS4GPU_CONTROLS_CAPTURE, PS4_ACT_CIRCLE, PS4_INPUT_KEYBOARD, 0, NULL);
  check("F1 is refused during a key capture", ps4_pad_capture_key(122, 1, 0) == 1 && g_cap.active &&
                                                 strstr(g_cap.message, "cannot be bound"),
        g_cap.message);
  check("key releases are not consumed", ps4_pad_capture_key(36, 0, 0) == 0, "release consumed");
  check("H is captured", ps4_pad_capture_key(4, 1, 0) == 1 && g_cap.question, "no question for H");
  ps4_pad_controls_command(PS4GPU_CONTROLS_RESOLVE, 0, 0, 0, NULL); // keep both
  view();
  check("keep both: H on Cross and Circle, both rows flagged as conflicts",
        g_view.rows[PS4_ACT_CIRCLE].conflict[0] && g_view.rows[PS4_ACT_CROSS].conflict[0] &&
            !strcmp(g_view.rows[PS4_ACT_CIRCLE].binding[0], "H"),
        g_view.rows[PS4_ACT_CIRCLE].binding[0]);
  // Add (Square on the cell): Circle += L.
  ps4_pad_controls_command(PS4GPU_CONTROLS_CAPTURE, PS4_ACT_CIRCLE, PS4_INPUT_KEYBOARD, 1, NULL);
  ps4_pad_capture_key(37, 1, 0);
  view();
  check("add mode appends", !strcmp(g_view.rows[PS4_ACT_CIRCLE].binding[0], "H, L"), g_view.rows[PS4_ACT_CIRCLE].binding[0]);
  ps4_pad_controls_command(PS4GPU_CONTROLS_CAPTURE, PS4_ACT_SQUARE, PS4_INPUT_KEYBOARD, 0, NULL);
  ps4_pad_capture_key(53, 1, 0); // Escape
  check("Escape cancels a key capture", !g_cap.active && strstr(g_cap.message, "Cancelled"), g_cap.message);
  ps4_pad_controls_command(PS4GPU_CONTROLS_CAPTURE, PS4_ACT_SQUARE, PS4_INPUT_PAD, 0, NULL);
  read_at(7000);
  read_at(12100); // more than 5 s later, nothing pressed
  check("a controller capture times out after 5 s", !g_cap.active && strstr(g_cap.message, "5 seconds"), g_cap.message);
  // key.N@13000+100 during a keyboard capture of Square (script keyboard capture).
  ps4_pad_controls_command(PS4GPU_CONTROLS_CAPTURE, PS4_ACT_SQUARE, PS4_INPUT_KEYBOARD, 0, NULL);
  read_at(12900);
  read_at(13000);
  view();
  check("key.N script step captured for Square (keyboard)", !strcmp(g_view.rows[PS4_ACT_SQUARE].binding[0], "N"),
        g_view.rows[PS4_ACT_SQUARE].binding[0]);
  ps4_pad_controls_command(PS4GPU_CONTROLS_CLEAR, PS4_ACT_L1, PS4_INPUT_KEYBOARD, 0, NULL);
  view();
  check("clear unbinds", !strcmp(g_view.rows[PS4_ACT_L1].binding[0], "(none)"), g_view.rows[PS4_ACT_L1].binding[0]);
  ps4_pad_controls_command(PS4GPU_CONTROLS_CHOOSE, 0, 0, 0, NULL); // Automatic
  text = file_text(config_path);
  check("controller choice saved", strstr(text, "controller = \"auto\"") != NULL, "controller not auto in file");
  ps4_pad_controls_command(PS4GPU_CONTROLS_CHOOSE, 0, 0, 1, NULL); // back to keyboard only
  ps4_pad_controls_command(PS4GPU_CONTROLS_RESET, 0, PS4_INPUT_KEYBOARD, 0, NULL);
  g_menu_open = 0;
  ps4_pad_handle_key(40, 1);
  expect_buttons("reset keyboard: K is Cross again (live)", 14000, CROSS);
  ps4_pad_handle_key(40, 0);
  expect_buttons("controller bindings kept by a keyboard reset (pad.X still Triangle)", 14500, TRIANGLE);
  ps4_pad_controls_command(PS4GPU_CONTROLS_RESET, 0, -1, 0, NULL);
  expect_buttons("reset all: pad.X is Square again", 15000, SQUARE);
  text = file_text(config_path);
  check("reset all saved defaults", strstr(text, "cross = [\"Space\", \"Return\", \"K\", \"Z\"]") &&
                                        strstr(text, "controller = \"auto\""),
        "defaults not in the file");

  // iOS hardware keyboard: USB HID usages (UIKey.keyCode) map to the macOS key codes of the same keys.
  check("HID usages map to the macOS key codes",
        ps4_input_key_from_hid_usage(0x04) == 0 && ps4_input_key_from_hid_usage(0x1D) == 6 &&
            ps4_input_key_from_hid_usage(0x1E) == 18 && ps4_input_key_from_hid_usage(0x28) == 36 &&
            ps4_input_key_from_hid_usage(0x29) == 53 && ps4_input_key_from_hid_usage(0x3A) == 122 &&
            ps4_input_key_from_hid_usage(0x52) == 126 && ps4_input_key_from_hid_usage(0xE1) == 56,
        "wrong macOS code");
  check("HID usages without a key name are unmapped",
        ps4_input_key_from_hid_usage(0x00) == -1 && ps4_input_key_from_hid_usage(0x39) == -1 &&
            ps4_input_key_from_hid_usage(0x53) == -1 && ps4_input_key_from_hid_usage(0x200) == -1,
        "mapped");
  check("mapped HID keys have the names the bindings use",
        !strcmp(ps4_input_key_name(ps4_input_key_from_hid_usage(0x3A)), "F1") &&
            !strcmp(ps4_input_key_name(ps4_input_key_from_hid_usage(0x52)), "Up"),
        "no name");

  printf("SUMMARY pass=%d fail=%d\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
