// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu: scales the game frame into the letterbox rectangle of the drawable (decision 0007).
// Mode 0: one bilinear sample (the same filter as the default blit; used after FSR 1, which
// already produced the output size, and after FXAA with the Linear scaling filter).
// Mode 1: downscale with an area filter in linear light: taps x taps bilinear samples spread evenly
// over the output pixel's footprint (scale source pixels wide), so every source pixel contributes
// (a box filter widened by the bilinear tent), instead of the 2x2 texels a single bilinear sample
// reads. The input is bound through an sRGB view in this mode, so the hardware decodes to linear
// before filtering; the sum is encoded back to sRGB for the UNORM output.
// Input and output otherwise hold sRGB-encoded values (UNORM formats), as the presenter's frame does.
#version 450

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;

layout(binding = 0) uniform sampler2D src;

layout(push_constant) uniform Params {
    vec2 src_size; // source pixels
    vec2 scale;    // source pixels per output pixel (> 1 in mode 1)
    int mode;
    int taps;      // mode 1: samples per axis (ceil(scale), at most 8)
} p;

vec3 ToSrgb(vec3 c) {
    return mix(1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, c * 12.92, lessThanEqual(c, vec3(0.0031308)));
}

void main() {
    if (p.mode == 0) {
        color = vec4(textureLod(src, uv, 0.0).rgb, 1.0);
        return;
    }
    // Footprint of this output pixel in normalized source coordinates.
    const vec2 footprint = p.scale / p.src_size;
    const vec2 origin = uv - 0.5 * footprint;
    const float n = float(p.taps);
    vec3 sum = vec3(0.0);
    for (int y = 0; y < p.taps; ++y) {
        for (int x = 0; x < p.taps; ++x) {
            const vec2 at = origin + (vec2(x, y) + 0.5) / n * footprint;
            sum += textureLod(src, at, 0.0).rgb;
        }
    }
    color = vec4(ToSrgb(clamp(sum / (n * n), 0.0, 1.0)), 1.0);
}
