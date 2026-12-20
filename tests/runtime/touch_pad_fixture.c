// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Checks for modules/libScePad/ps4_touch_pad.h, the on-screen controls of iPhone held upright or in tabletop
 * posture: layout in the rectangles of those postures, buttons, d-pad sectors, sliding, sticks, several
 * fingers and bad input. Pure arithmetic: no game data.
 * Prints "PASS name" / "FAIL name" and "SUMMARY pass=N fail=M"; exits 1 on any failure.
 */
#include "ps4_touch_pad.h"

#include <stdio.h>

static int g_pass, g_fail;

static void check(const char *name, int ok) {
    printf("%s %s\n", ok ? "PASS" : "FAIL", name);
    if (ok) g_pass++;
    else g_fail++;
}

static int inside_rect(const Ps4TouchPad *p, float w, float h) {
    for (int i = 0; i < PS4_TP_COUNT; i++) {
        const Ps4TouchPadItem *a = &p->item[i];
        if (a->x - a->hw < -0.01f || a->y - a->hh < -0.01f || a->x + a->hw > w + 0.01f || a->y + a->hh > h + 0.01f)
            return 0;
    }
    return 1;
}

static int apart(const Ps4TouchPad *p) {
    for (int i = 0; i < PS4_TP_COUNT; i++)
        for (int j = i + 1; j < PS4_TP_COUNT; j++) {
            const Ps4TouchPadItem *a = &p->item[i], *b = &p->item[j];
            if (a->round && b->round) {
                if (hypotf(a->x - b->x, a->y - b->y) < a->hw + b->hw) return 0;
            } else if (fabsf(a->x - b->x) < a->hw + b->hw - 0.01f && fabsf(a->y - b->y) < a->hh + b->hh - 0.01f) {
                return 0;
            }
        }
    return 1;
}

static uint32_t press(Ps4TouchPad *p, int element, float dx, float dy) {
    const Ps4TouchPadItem *i = &p->item[element];
    ps4_touch_pad_event(p, 1, PS4_TOUCH_PAD_DOWN, i->x + dx * i->hw, i->y + dy * i->hh);
    const uint32_t buttons = ps4_touch_pad_state(p).buttons;
    ps4_touch_pad_event(p, 1, PS4_TOUCH_PAD_UP, 0, 0);
    return buttons;
}

int main(void) {
    Ps4TouchPad pad;
    const Ps4TouchLayout full = {.sticks = 1, .triggers = 1};
    Ps4TouchLayout custom = {0};
    ps4_touch_pad_layout(&pad, 669, 373, &custom);
    check("gameplay hides both sticks and triggers", pad.hidden ==
          ((1u << PS4_TP_LEFT_STICK) | (1u << PS4_TP_RIGHT_STICK) | (1u << PS4_TP_L2) | (1u << PS4_TP_R2)));
    check("hidden triggers are inert", !press(&pad, PS4_TP_L2, 0, 0) && !press(&pad, PS4_TP_R2, 0, 0));
    check("hidden sticks cannot capture a finger",
          !ps4_touch_pad_event(&pad, 1, PS4_TOUCH_PAD_DOWN, pad.item[PS4_TP_LEFT_STICK].x,
                               pad.item[PS4_TP_LEFT_STICK].y));
    custom.control[PS4_TP_CROSS].x = 0.5f;
    custom.control[PS4_TP_CROSS].y = 0.8f;
    custom.control[PS4_TP_CROSS].size = 1.5f;
    const Ps4TouchPadItem old = pad.item[PS4_TP_CROSS];
    ps4_touch_pad_layout(&pad, 669, 373, &custom);
    check("resized hit target follows the button", press(&pad, PS4_TP_CROSS, 0.9f, 0) == ORBIS_PAD_BUTTON_CROSS &&
          pad.item[PS4_TP_CROSS].hw == old.hw * 1.5f && !ps4_touch_pad_buttons_at(&pad, old.x, old.y));
    custom.triggers = 1;
    ps4_touch_pad_layout(&pad, 320, 212, &custom);
    check("position scales with panel and triggers restore independently",
          pad.item[PS4_TP_CROSS].x == 160 && press(&pad, PS4_TP_R2, 0, 0) == ORBIS_PAD_BUTTON_R2 &&
          (pad.hidden & (1u << PS4_TP_LEFT_STICK)));
    custom.control[PS4_TP_CROSS].x = 1;
    custom.control[PS4_TP_CROSS].y = 0;
    ps4_touch_pad_layout(&pad, 320, 212, &custom);
    check("keep edited controls off the toolbar and inside edges",
          pad.item[PS4_TP_CROSS].x + pad.item[PS4_TP_CROSS].hw <= 320 &&
          pad.item[PS4_TP_CROSS].y == pad.item[PS4_TP_CROSS].hh);
    // Rectangles: the smallest allowed, iPhone Duo tabletop and upright (from the view-area rule), very wide.
    const float sizes[][2] = {{320, 260}, {360, 290}, {669, 421.5f}, {669, 540.7f}, {1000, 260}};
    int fits = 1, separate = 1;
    for (int i = 0; i < 5; i++) {
        ps4_touch_pad_layout(&pad, sizes[i][0], sizes[i][1], &full);
        fits &= inside_rect(&pad, sizes[i][0], sizes[i][1]);
        separate &= apart(&pad);
    }
    check("every control lies inside the rectangle", fits);
    check("no two controls overlap", separate);
    ps4_touch_pad_layout(&pad, 320, 260, &full);
    check("smallest rectangle: face buttons at least 44 pt across", 2 * pad.item[PS4_TP_CROSS].hw >= 44.f);

    ps4_touch_pad_layout(&pad, 669, 421.5f, &full);
    static const struct { int element; uint32_t bit; } buttons[] = {
        {PS4_TP_CROSS, ORBIS_PAD_BUTTON_CROSS},     {PS4_TP_CIRCLE, ORBIS_PAD_BUTTON_CIRCLE},
        {PS4_TP_SQUARE, ORBIS_PAD_BUTTON_SQUARE},   {PS4_TP_TRIANGLE, ORBIS_PAD_BUTTON_TRIANGLE},
        {PS4_TP_L1, ORBIS_PAD_BUTTON_L1},           {PS4_TP_R1, ORBIS_PAD_BUTTON_R1},
        {PS4_TP_L2, ORBIS_PAD_BUTTON_L2},           {PS4_TP_R2, ORBIS_PAD_BUTTON_R2},
        {PS4_TP_OPTIONS, ORBIS_PAD_BUTTON_OPTIONS}, {PS4_TP_TOUCH_PAD, ORBIS_PAD_BUTTON_TOUCH_PAD}};
    int each = 1;
    for (int i = 0; i < 10; i++) each &= press(&pad, buttons[i].element, 0, 0) == buttons[i].bit;
    check("each button presses its own PS4 button", each);
    check("d-pad: the four directions",
          press(&pad, PS4_TP_DPAD, 0, -0.7f) == ORBIS_PAD_BUTTON_UP &&
              press(&pad, PS4_TP_DPAD, 0, 0.7f) == ORBIS_PAD_BUTTON_DOWN &&
              press(&pad, PS4_TP_DPAD, -0.7f, 0) == ORBIS_PAD_BUTTON_LEFT &&
              press(&pad, PS4_TP_DPAD, 0.7f, 0) == ORBIS_PAD_BUTTON_RIGHT);
    check("d-pad: a diagonal holds two, the middle none",
          press(&pad, PS4_TP_DPAD, 0.5f, -0.5f) == (ORBIS_PAD_BUTTON_UP | ORBIS_PAD_BUTTON_RIGHT) &&
              press(&pad, PS4_TP_DPAD, 0, 0) == 0);

    const Ps4TouchPadItem cross = pad.item[PS4_TP_CROSS], circle = pad.item[PS4_TP_CIRCLE],
                          stick = pad.item[PS4_TP_LEFT_STICK], right = pad.item[PS4_TP_RIGHT_STICK];
    ps4_touch_pad_event(&pad, 7, PS4_TOUCH_PAD_DOWN, cross.x, cross.y);
    ps4_touch_pad_event(&pad, 7, PS4_TOUCH_PAD_MOVE, circle.x, circle.y);
    check("a finger slides from one button to the next", ps4_touch_pad_state(&pad).buttons == ORBIS_PAD_BUTTON_CIRCLE);
    ps4_touch_pad_event(&pad, 7, PS4_TOUCH_PAD_UP, 0, 0);

    ps4_touch_pad_event(&pad, 1, PS4_TOUCH_PAD_DOWN, stick.x, stick.y);
    Ps4TouchPadState s = ps4_touch_pad_state(&pad);
    check("stick: centred at its middle", s.lx == 128 && s.ly == 128 && s.buttons == 0);
    ps4_touch_pad_event(&pad, 1, PS4_TOUCH_PAD_MOVE, stick.x + 900, stick.y);
    s = ps4_touch_pad_state(&pad);
    check("stick: full right, clamped, held outside its circle", s.lx == 255 && s.ly == 128 && s.rx == 128);
    ps4_touch_pad_event(&pad, 2, PS4_TOUCH_PAD_DOWN, right.x, right.y - right.hw);
    ps4_touch_pad_event(&pad, 3, PS4_TOUCH_PAD_DOWN, cross.x, cross.y);
    s = ps4_touch_pad_state(&pad);
    check("two sticks and a button at once", s.lx == 255 && s.ry == 1 && s.buttons == ORBIS_PAD_BUTTON_CROSS);
    ps4_touch_pad_release(&pad);
    s = ps4_touch_pad_state(&pad);
    check("release: nothing held", s.buttons == 0 && s.lx == 128 && s.ry == 128);

    check("a finger between controls holds nothing",
          !ps4_touch_pad_event(&pad, 9, PS4_TOUCH_PAD_DOWN, 334, 5) && ps4_touch_pad_state(&pad).buttons == 0);
    ps4_touch_pad_release(&pad);
    check("an unknown finger moving or lifting changes nothing",
          !ps4_touch_pad_event(&pad, 5, PS4_TOUCH_PAD_MOVE, cross.x, cross.y) &&
              !ps4_touch_pad_event(&pad, 5, PS4_TOUCH_PAD_UP, cross.x, cross.y) &&
              ps4_touch_pad_state(&pad).buttons == 0);
    int held = 0;
    for (uintptr_t id = 1; id <= PS4_TOUCH_PAD_FINGERS + 1; id++)
        held += ps4_touch_pad_event(&pad, id, PS4_TOUCH_PAD_DOWN, cross.x, cross.y);
    check("more fingers than slots: the extra one is ignored", held == PS4_TOUCH_PAD_FINGERS);
    ps4_touch_pad_layout(&pad, 0, 0, &full);
    check("empty rectangle: no controls respond",
          !ps4_touch_pad_event(&pad, 1, PS4_TOUCH_PAD_DOWN, 0, 0) && ps4_touch_pad_state(&pad).buttons == 0);

    printf("SUMMARY pass=%d fail=%d\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
