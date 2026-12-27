// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu: the settings menu's fonts, compressed at build time by ImGui's binary_to_compressed_c: headings
// (Barlow Condensed Black) and text (Barlow Semi Condensed SemiBold), both SIL OFL 1.1 from fonts/, and
// NotoSans-Regular.ttf (SIL OFL 1.1, from the exported shadPS4 sources) for the characters they lack. The
// declarations give the generated const definitions external linkage (as shadPS4's font_data.cpp does).
extern const unsigned int ps4gpu_menu_font_compressed_size;
extern const unsigned char ps4gpu_menu_font_compressed_data[];
extern const unsigned int ps4gpu_menu_heading_compressed_size;
extern const unsigned char ps4gpu_menu_heading_compressed_data[];
extern const unsigned int ps4gpu_menu_text_compressed_size;
extern const unsigned char ps4gpu_menu_text_compressed_data[];

#include "ps4gpu_menu_font.g.cpp"
#include "ps4gpu_menu_heading.g.cpp"
#include "ps4gpu_menu_text.g.cpp"
