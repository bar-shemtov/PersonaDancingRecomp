// SPDX-License-Identifier: GPL-2.0-only
// SDL input belongs to the window thread. Guest threads only read snapshots.
#include <SDL3/SDL.h>
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "ps4_config.h"
#include "ps4_host_pause.h"
#include "ps4_pad.h"
#include "ps4_settings_menu.h"
#include "ps4gpu.h"

static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static Ps4InputRaw held, tapped;
static bool focused = true;
static SDL_Gamepad *controller;
static SDL_JoystickID controller_id;
static struct { int32_t handle, user; } slots[4];
static int32_t next_handle = 1;

// Probe timing follows ps4_pad.m's process uptime, including the time before
// SDL was initialized. /proc/self/stat field 22 is measured in boot ticks.
static uint64_t start_ms;
static struct ScriptStep {
    int device, source;
    uint64_t start, hold, period, count;
} script[64];
static size_t step_count;
static pthread_once_t initialized = PTHREAD_ONCE_INIT;

static void script_error(const char *where) {
    fprintf(stderr, "[pad] invalid PS4_PAD_SCRIPT at '%s'\n", where);
    exit(2);
}

static uint64_t number(const char **text) {
    char *end;
    if (**text < '0' || **text > '9') script_error(*text);
    errno = 0;
    uint64_t value = strtoull(*text, &end, 10);
    if (errno) script_error(*text);
    *text = end;
    return value;
}

static void init_script(void) {
    const char *p = getenv("PS4_PAD_SCRIPT");
    if (!p || !*p) return;
    FILE *stat = fopen("/proc/self/stat", "r");
    char line[4096];
    char *field = stat && fgets(line, sizeof(line), stat) ? strrchr(line, ')') : NULL;
    if (stat) fclose(stat);
    long hz = sysconf(_SC_CLK_TCK);
    // Skip comm (which can contain spaces and parentheses), then fields 3..21.
    for (int i = 2; field && i < 22; ++i) field = strchr(field + 1, ' ');
    uint64_t ticks;
    if (!field || hz <= 0 || sscanf(field, "%" SCNu64, &ticks) != 1) {
        fprintf(stderr, "[pad] failed to read process start time\n");
        exit(2);
    }
    start_ms = ticks * 1000 / hz;
    while (*p) {
        const char *at = strchr(p, '@');
        char name[40];
        if (!at || at == p || (size_t)(at - p) >= sizeof(name) || step_count == SDL_arraysize(script))
            script_error(p);
        memcpy(name, p, at - p);
        name[at - p] = 0;
        struct ScriptStep *step = &script[step_count++];
        if (!strncmp(name, "key.", 4)) {
            step->device = PS4_INPUT_KEYBOARD;
            step->source = ps4_input_key_from_name(name + 4);
            if (step->source < 0 || ps4_input_key_reserved(step->source)) script_error(p);
        } else if (!strncmp(name, "pad.", 4)) {
            step->device = PS4_INPUT_PAD;
            step->source = ps4_input_pad_from_name(name + 4);
            if (step->source < 0) script_error(p);
        } else {
            step->device = -1;
            step->source = ps4_input_action_from_key(name);
            if (!ps4_input_action_button(step->source)) script_error(p);
        }
        p = at + 1;
        step->start = number(&p);
        if (*p != '+') script_error(p);
        ++p;
        step->hold = number(&p);
        if (*p == '/') {
            ++p;
            step->period = number(&p);
            if (!step->period || step->period < step->hold) script_error(p);
            if (*p == '*') {
                ++p;
                step->count = number(&p);
                if (!step->count) script_error(p);
            }
        }
        if (!*p) break;
        if (*p != ',' || !p[1]) script_error(p);
        ++p;
    }
    fprintf(stderr, "[pad] PS4_PAD_SCRIPT: %zu step(s)\n", step_count);
}

static uint32_t apply_script(Ps4InputRaw *raw, uint64_t ms) {
    uint32_t buttons = 0;
    for (size_t i = 0; i < step_count; ++i) {
        const struct ScriptStep *step = &script[i];
        if (ms < step->start) continue;
        uint64_t elapsed = ms - step->start;
        if (step->period) {
            if (step->count && elapsed / step->period >= step->count) continue;
            elapsed %= step->period;
        }
        if (elapsed >= step->hold) continue;
        if (step->device == PS4_INPUT_KEYBOARD) raw->keys[step->source] = 1;
        else if (step->device == PS4_INPUT_PAD) raw->pad[step->source] = 1.f;
        else buttons |= ps4_input_action_button(step->source);
    }
    return buttons;
}

static Ps4InputSettings settings(void) {
    Ps4Config *cfg = ps4_config_get();
    ps4_config_lock();
    Ps4InputSettings input = cfg->effective.input;
    ps4_config_unlock();
    return input;
}

static const struct { SDL_GamepadButton button; int source; } buttons[] = {
    {SDL_GAMEPAD_BUTTON_SOUTH, PS4_PAD_A}, {SDL_GAMEPAD_BUTTON_EAST, PS4_PAD_B},
    {SDL_GAMEPAD_BUTTON_WEST, PS4_PAD_X}, {SDL_GAMEPAD_BUTTON_NORTH, PS4_PAD_Y},
    {SDL_GAMEPAD_BUTTON_DPAD_UP, PS4_PAD_DPAD_UP}, {SDL_GAMEPAD_BUTTON_DPAD_DOWN, PS4_PAD_DPAD_DOWN},
    {SDL_GAMEPAD_BUTTON_DPAD_LEFT, PS4_PAD_DPAD_LEFT}, {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, PS4_PAD_DPAD_RIGHT},
    {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, PS4_PAD_LEFT_SHOULDER},
    {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, PS4_PAD_RIGHT_SHOULDER},
    {SDL_GAMEPAD_BUTTON_LEFT_STICK, PS4_PAD_LEFT_STICK_BUTTON},
    {SDL_GAMEPAD_BUTTON_RIGHT_STICK, PS4_PAD_RIGHT_STICK_BUTTON},
    {SDL_GAMEPAD_BUTTON_START, PS4_PAD_MENU}, {SDL_GAMEPAD_BUTTON_BACK, PS4_PAD_OPTIONS},
    {SDL_GAMEPAD_BUTTON_TOUCHPAD, PS4_PAD_TOUCHPAD},
};

static void set_axis(SDL_GamepadAxis axis, Sint16 value) {
    static const int negative[] = {
        [SDL_GAMEPAD_AXIS_LEFTX] = PS4_PAD_LEFT_STICK_LEFT,
        [SDL_GAMEPAD_AXIS_LEFTY] = PS4_PAD_LEFT_STICK_UP,
        [SDL_GAMEPAD_AXIS_RIGHTX] = PS4_PAD_RIGHT_STICK_LEFT,
        [SDL_GAMEPAD_AXIS_RIGHTY] = PS4_PAD_RIGHT_STICK_UP,
    };
    if (axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER || axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) {
        int source = axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER ? PS4_PAD_LEFT_TRIGGER : PS4_PAD_RIGHT_TRIGGER;
        held.pad[source] = value > 0 ? value / 32767.f : 0.f;
    } else if ((unsigned)axis < SDL_arraysize(negative)) {
        // Each direction in ps4_input_map.h is followed by its opposite.
        held.pad[negative[axis]] = value < 0 ? -value / 32768.f : 0.f;
        held.pad[negative[axis] + 1] = value > 0 ? value / 32767.f : 0.f;
    }
}

// Product category stored with a chosen controller, in the macOS names where
// they exist (GCController.productCategory), so config.toml stays portable.
static const char *category(SDL_JoystickID id) {
    switch (SDL_GetGamepadTypeForID(id)) {
    case SDL_GAMEPAD_TYPE_PS5: return "DualSense";
    case SDL_GAMEPAD_TYPE_PS4: return "DualShock 4";
    case SDL_GAMEPAD_TYPE_PS3: return "DualShock 3";
    case SDL_GAMEPAD_TYPE_XBOX360:
    case SDL_GAMEPAD_TYPE_XBOXONE: return "Xbox";
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return "Switch Pro";
    default: return "Gamepad";
    }
}

static const char *gamepad_name(SDL_JoystickID id) {
    const char *name = SDL_GetGamepadNameForID(id);
    return name && *name ? name : "Unnamed controller";
}

// The controller the current choice selects: a saved one by name and category,
// then by name, else the first connected one (*missing = 1 when it was saved).
static SDL_JoystickID choose_controller(const Ps4InputSettings *input, const SDL_JoystickID *ids, int count,
                                        int *missing) {
    *missing = 0;
    if (input->controller_mode == PS4_CONTROLLER_KEYBOARD || count <= 0) return 0;
    if (input->controller_mode == PS4_CONTROLLER_DEVICE) {
        for (int pass = 0; pass < 2; ++pass)
            for (int i = 0; i < count; ++i)
                if (!strcmp(gamepad_name(ids[i]), input->controller_name) &&
                    (pass || !strcmp(category(ids[i]), input->controller_category)))
                    return ids[i];
        *missing = 1;
    }
    return ids[0];
}

// SDL enumerates already connected pads with ADDED events at startup.
static void select_controller(void) {
    Ps4InputSettings input = settings();
    int count = 0, missing;
    SDL_JoystickID *ids = SDL_GetGamepads(&count);
    SDL_JoystickID choice = choose_controller(&input, ids, count, &missing);
    SDL_free(ids);
    if (choice == controller_id) return;
    if (controller) SDL_CloseGamepad(controller);
    controller = choice ? SDL_OpenGamepad(choice) : NULL;
    controller_id = controller ? choice : 0;
    if (choice && !controller) fprintf(stderr, "[pad] SDL_OpenGamepad: %s\n", SDL_GetError());
    fprintf(stderr, "[pad] input: %s\n", controller ? SDL_GetGamepadName(controller) : "keyboard");
    memset(held.pad, 0, sizeof(held.pad));
    memset(tapped.pad, 0, sizeof(tapped.pad));
}

static void sample_controller(void) {
    if (!controller || !focused) return;
    for (size_t i = 0; i < SDL_arraysize(buttons); ++i)
        held.pad[buttons[i].source] = SDL_GetGamepadButton(controller, buttons[i].button);
    for (int i = 0; i < SDL_GAMEPAD_AXIS_COUNT; ++i) set_axis(i, SDL_GetGamepadAxis(controller, i));
}

void linux_pad_event(const SDL_Event *event) {
    pthread_mutex_lock(&mutex);
    switch (event->type) {
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        focused = false;
        memset(&held, 0, sizeof(held));
        memset(&tapped, 0, sizeof(tapped));
        break;
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
        focused = true;
        sample_controller();
        break;
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP: {
        int code = ps4_input_key_from_hid_usage(event->key.scancode);
        if (focused && code >= 0 && !event->key.repeat && !ps4_input_key_reserved(code)) {
            held.keys[code] = event->key.down;
            tapped.keys[code] |= event->key.down;
        }
        break;
    }
    case SDL_EVENT_GAMEPAD_ADDED:
    case SDL_EVENT_GAMEPAD_REMOVED:
    case SDL_EVENT_GAMEPAD_REMAPPED:
        select_controller();
        sample_controller();
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        if (focused && controller && event->gbutton.which == controller_id) {
            for (size_t i = 0; i < SDL_arraysize(buttons); ++i) {
                if (event->gbutton.button != buttons[i].button) continue;
                held.pad[buttons[i].source] = event->gbutton.down;
                if (event->gbutton.down) tapped.pad[buttons[i].source] = 1.f;
            }
        }
        break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        if (focused && controller && event->gaxis.which == controller_id)
            set_axis(event->gaxis.axis, event->gaxis.value);
        break;
    }
    pthread_mutex_unlock(&mutex);
}

void linux_pad_shutdown(void) {
    pthread_mutex_lock(&mutex);
    if (controller) SDL_CloseGamepad(controller);
    controller = NULL;
    controller_id = 0;
    memset(&held, 0, sizeof(held));
    memset(&tapped, 0, sizeof(tapped));
    pthread_mutex_unlock(&mutex);
}

int32_t scePadInit(void) {
    pthread_once(&initialized, init_script);
    return 0;
}

static int32_t open_pad(int32_t user, bool reuse) {
    scePadInit();
    pthread_mutex_lock(&mutex);
    int empty = -1;
    int32_t handle = -ENOMEM;
    for (size_t i = 0; i < SDL_arraysize(slots); ++i) {
        if (!slots[i].handle) empty = (int)i;
        else if (reuse && slots[i].user == user) {
            handle = slots[i].handle;
            break;
        }
    }
    if (handle < 0 && empty >= 0 && next_handle < INT32_MAX) {
        slots[empty].user = user;
        slots[empty].handle = handle = next_handle++;
    }
    pthread_mutex_unlock(&mutex);
    return handle;
}

int32_t scePadOpen(int32_t user, int32_t type, int32_t index, void *param) {
    (void)type;
    (void)index;
    (void)param;
    return open_pad(user, false);
}

int32_t scePadGetHandle(int32_t user, int32_t type, int32_t index) {
    (void)type;
    (void)index;
    return open_pad(user, true);
}

static int slot_index(int32_t handle) {
    if (handle > 0)
        for (size_t i = 0; i < SDL_arraysize(slots); ++i)
            if (slots[i].handle == handle) return (int)i;
    return -1;
}

int32_t scePadClose(int32_t handle) {
    pthread_mutex_lock(&mutex);
    int slot = slot_index(handle);
    if (slot >= 0) slots[slot].handle = 0;
    pthread_mutex_unlock(&mutex);
    return slot >= 0 ? 0 : -EINVAL;
}

// ---- Press-to-bind capture and the settings menu's Controls page ----
// A port of ps4_pad.m. Bindings and the controller choice live in config.toml
// ([input]); every pad read takes them from the configuration.

enum { CAPTURE_TIMEOUT_MS = 5000 };
#define CAPTURE_PRESS 0.6f   // a controller input counts as pressed for capture from here
#define CAPTURE_RELEASE 0.3f // and as released below this

static struct {
    int active, device, action, add;
    uint64_t start_ms;
    int armed;      // every input was released after the capture started
    int menu_block; // a controller input was captured: the menu gets no pad input until release
    int question, q_device, q_action, q_source, q_other, q_add;
    char question_text[256];
    char message[256];
    int message_error;
    int playstation_labels;
} cap = {.action = -1};

static char choice_names[PS4GPU_CONTROLS_MAX_CHOICES][128];
static char choice_categories[PS4GPU_CONTROLS_MAX_CHOICES][64];
static int choice_count;

static uint64_t uptime_ms(void) {
    return ps4_host_clock_ns() / 1000000;
}

static const char *device_name(int device) {
    return device == PS4_INPUT_KEYBOARD ? "keyboard" : "controller";
}

static const char *source_label(int device, int source) {
    const char *label = device == PS4_INPUT_KEYBOARD ? ps4_input_key_name(source)
                                                     : ps4_input_pad_label(source, cap.playstation_labels);
    return label ? label : "?";
}

static void message_locked(int error, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void message_locked(int error, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(cap.message, sizeof(cap.message), fmt, ap);
    va_end(ap);
    cap.message_error = error;
    fprintf(stderr, "[pad] controls: %s\n", cap.message);
}

// Applies the input settings and saves config.toml. 0, or an explanation in why.
static int input_save(const Ps4InputSettings *input, char *why, size_t size) {
    Ps4Config *cfg = ps4_config_get();
    ps4_config_lock();
    cfg->effective.input = cfg->file.input = *input;
    const int rc = ps4_config_save(cfg);
    if (rc != 0)
        snprintf(why, size, "%s",
                 cfg->file_error ? "applied for this run; not saved (the settings file has an error)" : cfg->error);
    ps4_config_unlock();
    return rc;
}

static void capture_apply_locked(int device, int action, int source, int add, int move) {
    Ps4InputSettings input = settings();
    Ps4InputBindings next = input.bindings;
    if (move) ps4_input_unbind_others(&next, device, source, action);
    if (ps4_input_bind(&next, device, action, source, add) != 0) {
        message_locked(1, "%s (%s) already has %d inputs; set it instead of adding", ps4_input_action_label(action),
                       device_name(device), PS4_INPUT_MAX_SOURCES);
        return;
    }
    input.bindings = next;
    char list[160], why[512] = "";
    ps4_input_describe(&input.bindings, device, action, cap.playstation_labels, list, sizeof(list));
    const int saved = input_save(&input, why, sizeof(why)) == 0;
    message_locked(!saved, "%s (%s) = %s%s%s", ps4_input_action_label(action), device_name(device), list,
                   saved ? "" : "; ", why);
}

static void capture_finish_locked(int source) {
    const int device = cap.device, action = cap.action, add = cap.add;
    cap.active = 0;
    Ps4InputSettings input = settings();
    const int other = ps4_input_find_conflict(&input.bindings, device, source, action);
    if (other >= 0) {
        cap.question = 1;
        cap.q_device = device;
        cap.q_action = action;
        cap.q_source = source;
        cap.q_other = other;
        cap.q_add = add;
        snprintf(cap.question_text, sizeof(cap.question_text), "%s is already bound to %s. Use it for %s?",
                 source_label(device, source), ps4_input_action_label(other), ps4_input_action_label(action));
        fprintf(stderr, "[pad] controls: conflict: %s\n", cap.question_text);
        return;
    }
    capture_apply_locked(device, action, source, add, 0);
}

static void capture_cancel_locked(const char *why) {
    if (!cap.active && !cap.question) return;
    cap.active = 0;
    cap.question = 0;
    message_locked(0, "%s; nothing changed", why);
}

static bool all_released(const float *pad) {
    for (int e = 0; e < PS4_PAD_ELEM_COUNT; e++)
        if (pad[e] >= CAPTURE_RELEASE) return false;
    return true;
}

// Every pad read: controller capture and timeouts. Keyboard captures come as key events.
static void capture_poll_locked(const float *pad) {
    if (!cap.active) {
        if (cap.menu_block && all_released(pad)) cap.menu_block = 0;
        return;
    }
    if (!ps4_settings_menu_is_open()) {
        capture_cancel_locked("The menu closed");
        return;
    }
    if (uptime_ms() - cap.start_ms > CAPTURE_TIMEOUT_MS) {
        capture_cancel_locked("No input within 5 seconds");
        return;
    }
    if (cap.device != PS4_INPUT_PAD) return;
    if (!cap.armed) {
        cap.armed = all_released(pad);
        return;
    }
    for (int e = 0; e < PS4_PAD_ELEM_COUNT; e++) {
        if (pad[e] >= CAPTURE_PRESS) {
            cap.menu_block = 1;
            capture_finish_locked(e);
            return;
        }
    }
}

// Window thread, every key event while the menu is open, before the menu's own handling.
int ps4_pad_capture_key(unsigned short code, int is_down, int is_repeat) {
    pthread_mutex_lock(&mutex);
    int consumed = 0;
    if (cap.active && cap.device == PS4_INPUT_KEYBOARD && is_down) {
        // Key releases still reach the menu: it saw the press that started the capture.
        consumed = 1;
        if (is_repeat) {
        } else if (code == 53) {
            capture_cancel_locked("Cancelled");
        } else if (code >= PS4_INPUT_KEY_CODES || !ps4_input_key_name(code) || ps4_input_key_reserved(code)) {
            message_locked(1, "That key cannot be bound (Escape, F1 and Super are reserved); press another key");
        } else {
            capture_finish_locked(code);
        }
    }
    pthread_mutex_unlock(&mutex);
    return consumed;
}

void ps4_pad_capture_poll(void) {}

// The menu opened: keys held now must not stay pressed for the game.
void ps4_pad_release_keys(void) {
    pthread_mutex_lock(&mutex);
    memset(held.keys, 0, sizeof(held.keys));
    memset(tapped.keys, 0, sizeof(tapped.keys));
    pthread_mutex_unlock(&mutex);
}

// PlayStation button names: [display] buttonIcons asks for them, or it is automatic and the controller in use
// (else the saved one) is a DualSense or DualShock 4.
static bool playstation_labels(const char *category_name) {
    const int icons = ps4_config_get()->effective.button_icons;
    if (icons != PS4_BUTTON_ICONS_AUTO) return icons == PS4_BUTTON_ICONS_DS4;
    return !strcmp(category_name, "DualSense") || !strcmp(category_name, "DualShock 4");
}

void ps4_pad_controls_view(void *view_ptr, void *user) {
    (void)user;
    Ps4GpuControlsView *v = view_ptr;
    memset(v, 0, sizeof(*v));
    const Ps4InputSettings input = settings();
    int count = 0, missing;
    SDL_JoystickID *ids = SDL_GetGamepads(&count);
    const SDL_JoystickID selected = choose_controller(&input, ids, count, &missing);
    pthread_mutex_lock(&mutex);
    if (cap.active && uptime_ms() - cap.start_ms > CAPTURE_TIMEOUT_MS) capture_cancel_locked("No input within 5 seconds");
    snprintf(v->choices[0], sizeof(v->choices[0]), "Automatic (first connected controller)");
    snprintf(v->choices[1], sizeof(v->choices[1]), "Keyboard only (ignore controllers)");
    int n = 2;
    v->choice = input.controller_mode == PS4_CONTROLLER_KEYBOARD ? 1 : 0;
    for (int i = 0; i < count && n < PS4GPU_CONTROLS_MAX_CHOICES; ++i, ++n) {
        snprintf(choice_names[n], sizeof(choice_names[n]), "%s", gamepad_name(ids[i]));
        snprintf(choice_categories[n], sizeof(choice_categories[n]), "%s", category(ids[i]));
        snprintf(v->choices[n], sizeof(v->choices[n]), "%s (%s)", choice_names[n], choice_categories[n]);
        if (input.controller_mode == PS4_CONTROLLER_DEVICE && ids[i] == selected && !missing) v->choice = n;
    }
    if (input.controller_mode == PS4_CONTROLLER_DEVICE && missing && n < PS4GPU_CONTROLS_MAX_CHOICES) {
        snprintf(choice_names[n], sizeof(choice_names[n]), "%s", input.controller_name);
        snprintf(choice_categories[n], sizeof(choice_categories[n]), "%s", input.controller_category);
        snprintf(v->choices[n], sizeof(v->choices[n]), "%s (%s) - not connected", input.controller_name,
                 input.controller_category);
        v->choice = n++;
    }
    v->choice_count = choice_count = n;
    if (selected) {
        snprintf(v->active, sizeof(v->active), "%s%s (%s) and the keyboard",
                 missing ? "Saved controller not connected; using " : "", gamepad_name(selected), category(selected));
    } else {
        snprintf(v->active, sizeof(v->active), "%s",
                 input.controller_mode == PS4_CONTROLLER_KEYBOARD ? "The keyboard (controllers are ignored)"
                 : missing ? "The keyboard (the saved controller is not connected)"
                           : "The keyboard (no controller connected)");
    }
    cap.playstation_labels = playstation_labels(selected ? category(selected) : input.controller_category);
    SDL_free(ids);
    snprintf(v->pad_column, sizeof(v->pad_column), "Controller (%s labels)",
             cap.playstation_labels ? "PlayStation" : "Xbox");
    v->playstation_labels = cap.playstation_labels;
    v->row_count = PS4_ACT_COUNT;
    for (int a = 0; a < PS4_ACT_COUNT; a++) {
        snprintf(v->rows[a].label, sizeof(v->rows[a].label), "%s", ps4_input_action_label(a));
        for (int d = 0; d < PS4_INPUT_DEVICE_COUNT; d++) {
            ps4_input_describe(&input.bindings, d, a, cap.playstation_labels, v->rows[a].binding[d],
                               sizeof(v->rows[a].binding[d]));
            for (int i = 0; i < PS4_INPUT_MAX_SOURCES && input.bindings.source[d][a][i] >= 0; i++)
                if (ps4_input_find_conflict(&input.bindings, d, input.bindings.source[d][a][i], a) >= 0)
                    v->rows[a].conflict[d] = 1;
        }
    }
    v->capture_row = cap.active ? cap.action : -1;
    v->capture_device = cap.device;
    v->capture_add = cap.add;
    if (cap.active) {
        const uint64_t elapsed = uptime_ms() - cap.start_ms;
        v->capture_ms_left = elapsed >= CAPTURE_TIMEOUT_MS ? 0 : (int)(CAPTURE_TIMEOUT_MS - elapsed);
    }
    v->question = cap.question;
    snprintf(v->question_text, sizeof(v->question_text), "%s", cap.question_text);
    snprintf(v->message, sizeof(v->message), "%s", cap.message);
    v->message_error = cap.message_error;
    pthread_mutex_unlock(&mutex);
}

// Window thread: a new controller choice takes effect.
static void SDLCALL reselect(void *arg) {
    (void)arg;
    pthread_mutex_lock(&mutex);
    select_controller();
    sample_controller();
    pthread_mutex_unlock(&mutex);
}

void ps4_pad_controls_command(int command, int row, int device, int arg, void *user) {
    (void)user;
    pthread_mutex_lock(&mutex);
    Ps4InputSettings input = settings();
    const bool valid_row = row >= 0 && row < PS4_ACT_COUNT && (device == PS4_INPUT_KEYBOARD || device == PS4_INPUT_PAD);
    char why[512] = "";
    bool choose = false;
    switch (command) {
    case PS4GPU_CONTROLS_CAPTURE:
        if (!valid_row || cap.question) break;
        cap.active = 1;
        cap.device = device;
        cap.action = row;
        cap.add = arg != 0;
        cap.start_ms = uptime_ms();
        cap.armed = 0;
        cap.message[0] = '\0';
        fprintf(stderr, "[pad] controls: waiting for a %s input for %s (%s)\n", device_name(device),
                ps4_input_action_label(row), arg ? "add" : "replace");
        break;
    case PS4GPU_CONTROLS_CANCEL:
        capture_cancel_locked("Cancelled");
        break;
    case PS4GPU_CONTROLS_RESOLVE:
        if (!cap.question) break;
        cap.question = 0;
        capture_apply_locked(cap.q_device, cap.q_action, cap.q_source, cap.q_add, arg != 0);
        break;
    case PS4GPU_CONTROLS_CLEAR:
        if (!valid_row) break;
        ps4_input_clear(&input.bindings, device, row);
        message_locked(input_save(&input, why, sizeof(why)) != 0, "%s (%s) unbound%s%s", ps4_input_action_label(row),
                       device_name(device), why[0] ? "; " : "", why);
        break;
    case PS4GPU_CONTROLS_RESET:
        if (device == PS4_INPUT_KEYBOARD || device == PS4_INPUT_PAD) ps4_input_default_bindings(&input.bindings, device);
        else ps4_input_defaults(&input);
        message_locked(input_save(&input, why, sizeof(why)) != 0, "%s reset to defaults%s%s",
                       device == PS4_INPUT_KEYBOARD ? "Keyboard bindings"
                       : device == PS4_INPUT_PAD    ? "Controller bindings"
                                                    : "All bindings and the controller choice",
                       why[0] ? "; " : "", why);
        choose = device != PS4_INPUT_KEYBOARD && device != PS4_INPUT_PAD;
        break;
    case PS4GPU_CONTROLS_CHOOSE:
        if (arg < 0 || arg >= choice_count) break;
        input.controller_mode = arg == 0 ? PS4_CONTROLLER_AUTO : arg == 1 ? PS4_CONTROLLER_KEYBOARD : PS4_CONTROLLER_DEVICE;
        snprintf(input.controller_name, sizeof(input.controller_name), "%s", arg >= 2 ? choice_names[arg] : "");
        snprintf(input.controller_category, sizeof(input.controller_category), "%s",
                 arg >= 2 ? choice_categories[arg] : "");
        message_locked(input_save(&input, why, sizeof(why)) != 0, "Game controller: %s%s%s",
                       arg == 0 ? "automatic" : arg == 1 ? "keyboard only" : input.controller_name,
                       why[0] ? "; " : "", why);
        choose = true;
        break;
    default:
        break;
    }
    pthread_mutex_unlock(&mutex);
    if (choose && !SDL_RunOnMainThread(reselect, NULL, false))
        fprintf(stderr, "[pad] controller choice applies at the next hot-plug: %s\n", SDL_GetError());
}

int32_t scePadReadState(int32_t handle, OrbisPadData *data) {
    if (!data) return -EINVAL;
    pthread_mutex_lock(&mutex);
    if (slot_index(handle) < 0) {
        pthread_mutex_unlock(&mutex);
        return -EINVAL;
    }
    // Keep short taps visible for one poll, even if the release has arrived.
    Ps4InputRaw raw = held;
    for (int i = 0; i < PS4_INPUT_KEY_CODES; ++i) raw.keys[i] |= tapped.keys[i];
    for (int i = 0; i < PS4_PAD_ELEM_COUNT; ++i)
        if (tapped.pad[i]) raw.pad[i] = 1.f;
    memset(&tapped, 0, sizeof(tapped));
    pthread_mutex_unlock(&mutex);

    uint32_t logical = 0;
    if (step_count) {
        struct timespec ts;
        if (clock_gettime(CLOCK_BOOTTIME, &ts)) return -errno;
        uint64_t now = (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
        logical = apply_script(&raw, now >= start_ms ? now - start_ms : 0);
    }
    Ps4InputSettings input = settings();
    Ps4InputOutput mapped;
    ps4_input_map(&input.bindings, &raw, &mapped);
    memset(data, 0, sizeof(*data));
    data->buttons = mapped.buttons | logical;
    data->leftStick = (stick){mapped.lx, mapped.ly};
    data->rightStick = (stick){mapped.rx, mapped.ry};
    data->analogButtons.l2 = (logical & ORBIS_PAD_BUTTON_L2) ? 255 : mapped.l2;
    data->analogButtons.r2 = (logical & ORBIS_PAD_BUTTON_R2) ? 255 : mapped.r2;
    // The settings menu takes the pad (and the L3+R3 chord) while it is open. While the
    // Controls page waits for a controller input, and until it is released, it sees none.
    pthread_mutex_lock(&mutex);
    capture_poll_locked(raw.pad);
    const bool blocked = (cap.active && cap.device == PS4_INPUT_PAD) || cap.menu_block;
    pthread_mutex_unlock(&mutex);
    if (blocked || ps4_settings_menu_filter_pad(data->buttons, data->leftStick.x, data->leftStick.y)) {
        data->buttons = 0;
        data->leftStick = data->rightStick = (stick){128, 128};
        data->analogButtons.l2 = data->analogButtons.r2 = 0;
    }
    data->connected = data->count = 1;
    data->timestamp = ps4_host_clock_ns() / 1000;
    return 0;
}

int32_t scePadRead(int32_t handle, OrbisPadData *data, int32_t count) {
    if (count <= 0) return -EINVAL;
    int32_t rc = scePadReadState(handle, data);
    return rc ? rc : 1;
}

void shim_scePadInit(GuestContext *ctx) {
    ctx->rax = scePadInit();
    SHIM_RETURN();
}

void shim_scePadOpen(GuestContext *ctx) {
    ctx->rax = (uint64_t)(int64_t)scePadOpen(ctx->rdi, ctx->rsi, ctx->rdx, NULL);
    SHIM_RETURN();
}

void shim_scePadGetHandle(GuestContext *ctx) {
    ctx->rax = (uint64_t)(int64_t)scePadGetHandle(ctx->rdi, ctx->rsi, ctx->rdx);
    SHIM_RETURN();
}

void shim_scePadClose(GuestContext *ctx) {
    ctx->rax = (uint64_t)(int64_t)scePadClose(ctx->rdi);
    SHIM_RETURN();
}

static int32_t read_guest(GuestContext *ctx, bool multiple) {
    uint64_t addr = ctx->rsi;
    OrbisPadData data;
    if (!addr || !ctx->mem_base || addr > ctx->mem_size || sizeof(data) > ctx->mem_size - addr) return -EINVAL;
    int32_t rc = multiple ? scePadRead(ctx->rdi, &data, ctx->rdx) : scePadReadState(ctx->rdi, &data);
    if (rc >= 0) memcpy(ctx->mem_base + addr, &data, sizeof(data));
    return rc;
}

void shim_scePadReadState(GuestContext *ctx) {
    ctx->rax = (uint64_t)(int64_t)read_guest(ctx, false);
    SHIM_RETURN();
}

void shim_scePadRead(GuestContext *ctx) {
    ctx->rax = (uint64_t)(int64_t)read_guest(ctx, true);
    SHIM_RETURN();
}

// The keyboard is always available, so an open handle reports a connected
// standard pad, like scePadReadState. Layout follows shadPS4 c9018ee
// OrbisPadControllerInformation (28 bytes); the touch pad is a DS4's 1920x943.
typedef struct {
    float pixel_density;
    uint16_t touch_width, touch_height;
    uint8_t dead_zone_left, dead_zone_right;
    uint8_t connection_type, connected_count;
    uint8_t connected;
    int32_t device_class;
    uint8_t reserved[8];
} ControllerInformation;
_Static_assert(sizeof(ControllerInformation) == 28, "OrbisPadControllerInformation layout");

static void *guest_out(GuestContext *ctx, uint64_t addr, size_t size) {
    if (!addr || !ctx->mem_base || addr > ctx->mem_size || size > ctx->mem_size - addr) return NULL;
    return ctx->mem_base + addr;
}

static bool valid_handle(int32_t handle) {
    pthread_mutex_lock(&mutex);
    bool ok = slot_index(handle) >= 0;
    pthread_mutex_unlock(&mutex);
    return ok;
}

void shim_scePadGetControllerInformation(GuestContext *ctx) {
    ControllerInformation *out = guest_out(ctx, ctx->rsi, sizeof(*out));
    int32_t rc = -EINVAL;
    if (out && valid_handle(ctx->rdi)) {
        *out = (ControllerInformation){.pixel_density = 1.f, .touch_width = 1920, .touch_height = 943,
                                       .dead_zone_left = 1, .dead_zone_right = 1,
                                       .connected_count = 1, .connected = 1};
        rc = 0;
    }
    ctx->rax = (uint64_t)(int64_t)rc;
    SHIM_RETURN();
}

// Light bar and rumble go to the selected SDL gamepad when it supports them.
// The mutex keeps the window thread from closing it during the call.
static int32_t pad_output(int32_t handle, const uint8_t *rgb, const uint8_t *motors) {
    pthread_mutex_lock(&mutex);
    int32_t rc = slot_index(handle) >= 0 ? 0 : -EINVAL;
    if (!rc && controller && rgb) SDL_SetGamepadLED(controller, rgb[0], rgb[1], rgb[2]);
    if (!rc && controller && motors)
        SDL_RumbleGamepad(controller, motors[1] * 257, motors[0] * 257, motors[0] || motors[1] ? 5000 : 0);
    pthread_mutex_unlock(&mutex);
    return rc;
}

void shim_scePadSetLightBar(GuestContext *ctx) {
    const uint8_t *color = guest_out(ctx, ctx->rsi, 4);
    ctx->rax = (uint64_t)(int64_t)(color ? pad_output(ctx->rdi, color, NULL) : -EINVAL);
    SHIM_RETURN();
}

void shim_scePadResetLightBar(GuestContext *ctx) {
    static const uint8_t blue[] = {0, 0, 64};
    ctx->rax = (uint64_t)(int64_t)pad_output(ctx->rdi, blue, NULL);
    SHIM_RETURN();
}

// OrbisPadVibrationParam is {largeMotor, smallMotor}. Rumble lasts until the
// guest changes it. SDL needs a duration, so five seconds bounds a missed stop.
void shim_scePadSetVibration(GuestContext *ctx) {
    const uint8_t *motors = guest_out(ctx, ctx->rsi, 2);
    ctx->rax = (uint64_t)(int64_t)(motors ? pad_output(ctx->rdi, NULL, motors) : -EINVAL);
    SHIM_RETURN();
}

// Motion sensors are not reported (ReadState leaves them zero), so these
// settings only need a valid handle.
#define PAD_SETTING(name) \
    void shim_##name(GuestContext *ctx) { \
        ctx->rax = (uint64_t)(int64_t)(valid_handle(ctx->rdi) ? 0 : -EINVAL); \
        SHIM_RETURN(); \
    }
PAD_SETTING(scePadResetOrientation)
PAD_SETTING(scePadSetMotionSensorState)
PAD_SETTING(scePadSetTiltCorrectionState)
PAD_SETTING(scePadSetAngularVelocityDeadbandState)

// Device class 0 is the standard controller, matching ps4_pad.m.
void shim_scePadDeviceClassGetExtendedInformation(GuestContext *ctx) {
    void *out = guest_out(ctx, ctx->rsi, 64);
    int32_t rc = out && valid_handle(ctx->rdi) ? 0 : -EINVAL;
    if (!rc) memset(out, 0, 64);
    ctx->rax = (uint64_t)(int64_t)rc;
    SHIM_RETURN();
}

void shim_scePadDeviceClassParseData(GuestContext *ctx) {
    void *out = guest_out(ctx, ctx->rdx, 64);
    int32_t rc = out && ctx->rsi && valid_handle(ctx->rdi) ? 0 : -EINVAL;
    if (!rc) memset(out, 0, 64);
    ctx->rax = (uint64_t)(int64_t)rc;
    SHIM_RETURN();
}

void shim_scePadEnableSpecificDeviceClass(GuestContext *ctx) {
    ctx->rax = 0;
    SHIM_RETURN();
}
