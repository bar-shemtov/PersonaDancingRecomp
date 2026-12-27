/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The look of every project-owned screen (docs/dev/ui-design.md): colours, spacing, shape, motion and
 * the labels of common actions. One definition for the iOS app (UIKit), the in-game menu and overlays
 * (Dear ImGui, the presenter) and the macOS launcher (SwiftUI, through -import-objc-header). Original
 * design: no game assets, logos or characters.
 *
 * Plain #define constants without casts or expressions, so C, C++, Objective-C and Swift all read
 * them. Colours are 0xRRGGBB (sRGB). Sizes are points (the in-game menu scales them by pixels per point). */
#ifndef PS4_UI_THEME_H
#define PS4_UI_THEME_H

/* Colours, after the game's own screens: saturated blue, white, amber and yellow, with a multicolour
 * triangle mosaic. Text pairs keep at least 4.5:1 contrast (tests/runtime/ui_theme_test.py). */
#define PS4_UI_NIGHT 0x0B0C7C      /* settings menu backdrop top, its help and prompt bar */
#define PS4_UI_DEEP 0x0A2F9E       /* backdrop top, title bars */
#define PS4_UI_SKY 0x0956D6        /* backdrop bottom */
#define PS4_UI_DISC 0x0A58DA       /* the large ringed disc on the backdrop */
#define PS4_UI_ROW 0x0A3FB0        /* list rows and buttons on blue; blue text on white */
#define PS4_UI_PANEL 0x0879D0      /* the settings menu's list disc; only white text on it */
#define PS4_UI_CYAN 0x35D4F5       /* rings and ornaments only */
#define PS4_UI_WHITE 0xFFFFFF      /* the selected band; text on blue */
#define PS4_UI_MUTED 0xCFE0FF      /* secondary text on blue */
#define PS4_UI_PALE 0x9DA6E6       /* the settings menu's pages that are not open, on its backdrop */
#define PS4_UI_PAPER 0xF0F3FA      /* dialogue boxes */
#define PS4_UI_PAPER_LINE 0xA9B4CC /* edges of white pills */
#define PS4_UI_INK 0x141A33        /* text on light and on amber; text shadows */
#define PS4_UI_INK_SOFT 0x464D66   /* secondary text on light */
#define PS4_UI_ORANGE 0xFFA412     /* primary actions, values, the selection mark */
#define PS4_UI_YELLOW 0xFFE23A     /* warnings and highlights on blue */
#define PS4_UI_AMBER_TEXT 0x8A4B00 /* warnings on light */
#define PS4_UI_DANGER 0xB00F3A     /* destructive actions on light */
#define PS4_UI_DANGER_ON_BLUE 0xFFD0D8
#define PS4_UI_CROSS 0x8FB4FF      /* the DualShock 4 style symbols, on ink */
#define PS4_UI_CIRCLE 0xFF8088
#define PS4_UI_SQUARE 0xF3A0DC
#define PS4_UI_TRIANGLE 0x52DDB5
#define PS4_UI_PINK 0xFF4FA8       /* mosaic only */
#define PS4_UI_PURPLE 0x7A4BE0     /* mosaic only */
#define PS4_UI_LIME 0xB8F03C       /* mosaic only */
/* Persona 5's look, beside the blue of Persona 3's: red, black and white, with hard torn edges. */
#define PS4_UI_P5_RED 0xD50A14     /* backdrop, the selected band; only white text on it */
#define PS4_UI_P5_DEEP 0x7C0208    /* shade of the backdrop */
#define PS4_UI_P5_BLACK 0x0B0A0C   /* plates and list panels; text on white */
#define PS4_UI_P5_SMOKE 0x2A272B   /* rows on black */
#define PS4_UI_P5_MUTED 0xD9D2D4   /* secondary text on black */
#define PS4_UI_P5_CYAN 0x6CF0EE    /* switches that are on, ornaments */
/* Persona 4's part of the settings menu's Games page: yellow with black text. */
#define PS4_UI_P4_YELLOW 0xFFD21E  /* its strip and mark; only black text on it */
#define PS4_UI_P4_SHADE 0xF2A900   /* dots on the strip */

/* Spacing and shape. Rows and buttons are nearly square boxes; only name tags lean (horizontal run per
 * unit of height, about 11 degrees). Headings are heavy upright capitals with a hard drop shadow. */
#define PS4_UI_SPACE_XS 4.0
#define PS4_UI_SPACE_S 8.0
#define PS4_UI_SPACE_M 12.0
#define PS4_UI_SPACE_L 16.0
#define PS4_UI_SPACE_XL 24.0
#define PS4_UI_SLANT 0.2
#define PS4_UI_CORNER 6.0
#define PS4_UI_FOCUS_LINE 3.0  /* amber outline of the focused control, beside the sparkle mark */
#define PS4_UI_TOUCH_MIN 48.0  /* smallest height of a tappable control */
#define PS4_UI_PANEL_WIDTH 560.0 /* widest dialog or card */

/* Motion, seconds. Zero with Reduce Motion. Nothing loops, flashes or moves on its own. */
#define PS4_UI_MOTION_FOCUS 0.12
#define PS4_UI_MOTION_ENTER 0.22

/* Labels of common actions, the same on every renderer. */
#define PS4_UI_LABEL_SELECT "Select"
#define PS4_UI_LABEL_BACK "Back"
#define PS4_UI_LABEL_DONE "Done"
#define PS4_UI_LABEL_OK "OK"
#define PS4_UI_LABEL_CANCEL "Cancel"
#define PS4_UI_LABEL_SECTION "Section"
#define PS4_UI_LABEL_ADJUST "Change"
#define PS4_UI_LABEL_SETTINGS "Settings"

#endif /* PS4_UI_THEME_H */
