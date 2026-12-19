// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu: labels the port adds to the game's own screens, drawn over the game image (the main menu's
// QUIT item: games/p3d/p3d_main_menu.c in the boot overlay). The game reports the label's state each
// time it draws the screen (ps4gpu_set_main_menu_quit in ps4gpu.h); a label not reported for a few
// frames is hidden, so it disappears with the screen.
#pragma once

#include <cstdint>

struct ImDrawList;

namespace Ps4Gpu::GameLabels {

// Present thread. now is NowUs(): a label is drawn while its report is fresh.
bool Wanted(uint64_t now);
// Present thread. The game image starts at (x, y) in drawable pixels; scale is drawable pixels per
// layout unit (the game lays out in 960x540).
void Draw(ImDrawList* dl, float x, float y, float scale, uint64_t now);

} // namespace Ps4Gpu::GameLabels
