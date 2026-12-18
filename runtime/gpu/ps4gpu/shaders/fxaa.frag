// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu: post-process anti-aliasing of the game frame (decision 0007), written for this project
// after the published FXAA 3.11 "quality" algorithm (T. Lottes, NVIDIA, 2011): luma edge
// detection, edge orientation from a 3x3 neighbourhood, a search along the edge for its ends, and a
// blend across the edge by the distance to the nearer end, plus a sub-pixel blend for 1-pixel
// features. The input holds sRGB-encoded (perceptual) values, which is what the luma test expects.
#version 450

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;

layout(binding = 0) uniform sampler2D src;

layout(push_constant) uniform Params {
    vec2 texel; // 1 / source size
} p;

const float EdgeThreshold = 0.125;     // relative local contrast needed to process a pixel
const float EdgeThresholdMin = 0.0312; // absolute contrast floor (dark areas)
const float SubpixQuality = 0.75;      // amount of sub-pixel blending
const int SearchSteps = 12;
const float StepScale[SearchSteps] = float[](1.0, 1.0, 1.0, 1.0, 1.0, 1.5, 2.0, 2.0, 2.0, 2.0, 4.0, 8.0);

float Luma(vec3 rgb) {
    return dot(rgb, vec3(0.299, 0.587, 0.114));
}

float LumaAt(vec2 at) {
    return Luma(textureLod(src, at, 0.0).rgb);
}

void main() {
    const vec3 rgb_m = textureLod(src, uv, 0.0).rgb;
    const float l_m = Luma(rgb_m);
    const float l_n = Luma(textureLodOffset(src, uv, 0.0, ivec2(0, -1)).rgb);
    const float l_s = Luma(textureLodOffset(src, uv, 0.0, ivec2(0, 1)).rgb);
    const float l_w = Luma(textureLodOffset(src, uv, 0.0, ivec2(-1, 0)).rgb);
    const float l_e = Luma(textureLodOffset(src, uv, 0.0, ivec2(1, 0)).rgb);
    const float l_max = max(l_m, max(max(l_n, l_s), max(l_w, l_e)));
    const float l_min = min(l_m, min(min(l_n, l_s), min(l_w, l_e)));
    const float range = l_max - l_min;
    if (range < max(EdgeThresholdMin, l_max * EdgeThreshold)) {
        color = vec4(rgb_m, 1.0);
        return;
    }
    const float l_nw = Luma(textureLodOffset(src, uv, 0.0, ivec2(-1, -1)).rgb);
    const float l_ne = Luma(textureLodOffset(src, uv, 0.0, ivec2(1, -1)).rgb);
    const float l_sw = Luma(textureLodOffset(src, uv, 0.0, ivec2(-1, 1)).rgb);
    const float l_se = Luma(textureLodOffset(src, uv, 0.0, ivec2(1, 1)).rgb);

    // Orientation: a horizontal edge has its contrast across rows.
    const float edge_h = abs(l_nw + l_ne - 2.0 * l_n) + 2.0 * abs(l_w + l_e - 2.0 * l_m) +
                         abs(l_sw + l_se - 2.0 * l_s);
    const float edge_v = abs(l_nw + l_sw - 2.0 * l_w) + 2.0 * abs(l_n + l_s - 2.0 * l_m) +
                         abs(l_ne + l_se - 2.0 * l_e);
    const bool horizontal = edge_h >= edge_v;

    // Which side of the pixel the edge lies on.
    const float l_1 = horizontal ? l_n : l_w;
    const float l_2 = horizontal ? l_s : l_e;
    const float grad_1 = l_1 - l_m;
    const float grad_2 = l_2 - l_m;
    const bool side_1 = abs(grad_1) >= abs(grad_2);
    const float grad_scaled = 0.25 * max(abs(grad_1), abs(grad_2));
    float step_len = horizontal ? p.texel.y : p.texel.x;
    float l_local;
    if (side_1) {
        step_len = -step_len;
        l_local = 0.5 * (l_1 + l_m);
    } else {
        l_local = 0.5 * (l_2 + l_m);
    }

    // Walk along the edge (half a pixel towards it) in both directions until the luma leaves it.
    vec2 edge_uv = uv;
    if (horizontal) {
        edge_uv.y += 0.5 * step_len;
    } else {
        edge_uv.x += 0.5 * step_len;
    }
    const vec2 along = horizontal ? vec2(p.texel.x, 0.0) : vec2(0.0, p.texel.y);
    vec2 uv_1 = edge_uv - along;
    vec2 uv_2 = edge_uv + along;
    float end_1 = LumaAt(uv_1) - l_local;
    float end_2 = LumaAt(uv_2) - l_local;
    bool done_1 = abs(end_1) >= grad_scaled;
    bool done_2 = abs(end_2) >= grad_scaled;
    for (int i = 1; i < SearchSteps && !(done_1 && done_2); ++i) {
        if (!done_1) {
            uv_1 -= along * StepScale[i];
            end_1 = LumaAt(uv_1) - l_local;
            done_1 = abs(end_1) >= grad_scaled;
        }
        if (!done_2) {
            uv_2 += along * StepScale[i];
            end_2 = LumaAt(uv_2) - l_local;
            done_2 = abs(end_2) >= grad_scaled;
        }
    }
    const float dist_1 = horizontal ? (uv.x - uv_1.x) : (uv.y - uv_1.y);
    const float dist_2 = horizontal ? (uv_2.x - uv.x) : (uv_2.y - uv.y);
    const bool nearer_1 = dist_1 < dist_2;
    const float dist = min(dist_1, dist_2);
    const float edge_len = dist_1 + dist_2;
    const float pixel_offset = 0.5 - dist / edge_len;
    // Only blend when the luma variation at the nearer end agrees with the centre.
    const bool centre_darker = l_m < l_local;
    const bool agrees = ((nearer_1 ? end_1 : end_2) < 0.0) != centre_darker;
    float offset = agrees ? pixel_offset : 0.0;

    // Sub-pixel aliasing (thin lines, single pixels).
    const float l_avg = (2.0 * (l_n + l_s + l_w + l_e) + l_nw + l_ne + l_sw + l_se) / 12.0;
    const float sub_1 = clamp(abs(l_avg - l_m) / range, 0.0, 1.0);
    const float sub_2 = (-2.0 * sub_1 + 3.0) * sub_1 * sub_1;
    offset = max(offset, sub_2 * sub_2 * SubpixQuality);

    vec2 final_uv = uv;
    if (horizontal) {
        final_uv.y += offset * step_len;
    } else {
        final_uv.x += offset * step_len;
    }
    color = vec4(textureLod(src, final_uv, 0.0).rgb, 1.0);
}
