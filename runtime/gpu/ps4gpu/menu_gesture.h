/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ps4gpu: the deliberate gestures that open the in-game settings menu, and the song screen's pause
 * button geometry. Plain C, header only, no dependencies: used by the menu (L3+R3 held), by the
 * runtime's pause button (modules/libScePad/ps4_p3d_menu_mouse.c) and iOS host (two fingers held),
 * and by tests/runtime/game_mouse_fixture.c.
 *
 * Why holds: a three-finger touch and an instant L3+R3 chord opened the menu by accident during
 * songs (notes and scratches use three fingers; sticks get pressed in the heat of play). A hold that
 * must stay still for most of a second does not happen while playing. F1 and Escape are unchanged. */
#ifndef PS4GPU_MENU_GESTURE_H
#define PS4GPU_MENU_GESTURE_H

#include <stdint.h>

/* Hold durations (milliseconds). */
#define PS4GPU_MENU_HOLD_PAUSE_BUTTON_MS 800u /* long press on the pause button during a song */
#define PS4GPU_MENU_HOLD_TWO_FINGER_MS 1000u  /* two fingers held still (outside songs; iOS) */
#define PS4GPU_MENU_HOLD_CHORD_MS 1000u       /* L3+R3 held (controller) */
/* Progress is drawn only after this much of a hold, so short presses show nothing. */
#define PS4GPU_MENU_HOLD_FEEDBACK_MS 150u
/* Two-finger hold: a finger whose path grows longer than this (960x540 layout units; about 15 points
 * on an 11 inch iPad, 9 on a 6.5 inch phone) cancels it. */
#define PS4GPU_MENU_HOLD_SLOP 12.0f

/* The pause button, in the game's 960x540 layout space (the 16:9 game image; ps4_game_mouse.h).
 * Drawn centred at the top of the image, above the HUD (the mood gauge at the top left and the
 * Up / Triangle targets stay clear; notes run from the centre to the six targets below y 50). The hit
 * rectangle is larger than the drawing (a finger's size) and lies inside the image, so it never
 * reaches the side bars of a wide phone (scratch areas). */
#define PS4GPU_PAUSE_BUTTON_X 480.0f /* centre of the drawing */
#define PS4GPU_PAUSE_BUTTON_Y 19.0f
#define PS4GPU_PAUSE_BUTTON_W 46.0f  /* drawing: the label pill (the button below it is narrower) */
#define PS4GPU_PAUSE_BUTTON_H 30.0f  /* drawing: label and button */
#define PS4GPU_PAUSE_HIT_X0 430.0f
#define PS4GPU_PAUSE_HIT_X1 530.0f
#define PS4GPU_PAUSE_HIT_Y0 0.0f
#define PS4GPU_PAUSE_HIT_Y1 50.0f

static inline int ps4gpu_pause_button_hit(float x, float y) {
    return x >= PS4GPU_PAUSE_HIT_X0 && x < PS4GPU_PAUSE_HIT_X1 && y >= PS4GPU_PAUSE_HIT_Y0 &&
           y < PS4GPU_PAUSE_HIT_Y1;
}

/* The book posture of a foldable iPhone runs the fold down the middle of the image, through the button.
 * For a fold covering x0..x1 (layout units) returns how far the button (drawing and hit rectangle) moves
 * sideways to clear it: to the right (trailing) unless the left is clearly shorter; 0 when the fold does
 * not reach the hit rectangle or neither side fits in the image. */
static inline float ps4gpu_pause_button_shift_for_fold(float x0, float x1) {
    if (!(x1 > x0) || x1 <= PS4GPU_PAUSE_HIT_X0 || x0 >= PS4GPU_PAUSE_HIT_X1) return 0.0f;
    const float right = x1 - PS4GPU_PAUSE_HIT_X0, left = PS4GPU_PAUSE_HIT_X1 - x0;
    const int right_fits = PS4GPU_PAUSE_HIT_X1 + right <= 960.0f, left_fits = PS4GPU_PAUSE_HIT_X0 >= left;
    if (right_fits && (!left_fits || right <= left + 8.0f)) return right;
    return left_fits ? -left : 0.0f;
}

/* A hold: feed it a sample whenever the condition may have changed (at least once per frame). */
typedef struct Ps4GpuHold {
    uint64_t start_us; /* when the condition began to hold; 0 = not holding */
    int state;         /* 0 holding (or idle), 1 completed, 2 cancelled: nothing until it is released */
} Ps4GpuHold;

/* held: the condition holds now. Returns 1 exactly once, at the first sample after it has held for
 * hold_ms without a cancel; 0 otherwise. A release resets it. */
static inline int ps4gpu_hold_update(Ps4GpuHold *h, int held, uint64_t now_us, uint32_t hold_ms) {
    if (!held) {
        h->start_us = 0;
        h->state = 0;
        return 0;
    }
    if (!h->start_us) {
        h->start_us = now_us ? now_us : 1;
        h->state = 0;
    }
    if (h->state != 0) return 0;
    if (now_us >= h->start_us && now_us - h->start_us >= (uint64_t)hold_ms * 1000u) {
        h->state = 1;
        return 1;
    }
    return 0;
}

/* The hold can no longer complete (the fingers moved): nothing until the condition is released. */
static inline void ps4gpu_hold_cancel(Ps4GpuHold *h) {
    if (h->start_us) h->state = 2;
}

/* Progress for drawing: 0..1 while a hold runs past PS4GPU_MENU_HOLD_FEEDBACK_MS, else -1. */
static inline float ps4gpu_hold_progress(const Ps4GpuHold *h, uint64_t now_us, uint32_t hold_ms) {
    if (!h->start_us || h->state != 0 || now_us < h->start_us) return -1.0f;
    const uint64_t held = now_us - h->start_us;
    if (held < (uint64_t)PS4GPU_MENU_HOLD_FEEDBACK_MS * 1000u) return -1.0f;
    const float p = (float)held / ((float)hold_ms * 1000.0f);
    return p > 1.0f ? 1.0f : p;
}

#endif /* PS4GPU_MENU_GESTURE_H */
