// POM2 Apple II Emulator — RetroArch slang port of the desktop glass pass.
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The bloom (halation) taps shared by pom2-bloom-h.slang and pom2-bloom-v.slang,
// the two legs of CrtEffectStack's kBloomFragmentShader (src/CrtEffectStack.cpp).
// The horizontal leg bright-passes its taps, so the vertical leg blurs an
// already bright-passed picture and no pass is spent on the threshold alone.
// [D] libretro glsl-shaders/bloom (hunterk, public domain) — revision not
//     recorded when it was ported: to be re-pinned. The knee and the folding
//     are Casso's (`bloom_h.hlsl` @ 2d899adf).
// The nine weights are row 12 of Pascal's triangle with its two outermost
// terms dropped: 924, 792, 495, 220, 66 over 4070. A step longer than one
// texel turns the taps into boxes that cover it, as on the desktop.

layout(std140, set = 0, binding = 0) uniform UBO
{
    mat4 MVP;
    vec4 SourceSize;
    vec4 FinalViewportSize;
    float POM2_BLOOM;
    float POM2_BLOOM_RADIUS;
    float POM2_BLOOM_THRESHOLD;
} params;

#pragma parameter POM2_BLOOM "POM2 bloom (halation)" 0.0 0.0 1.0 0.01
#pragma parameter POM2_BLOOM_RADIUS "POM2 bloom radius (dots of the 560-dot line)" 2.0 0.5 6.0 0.1
#pragma parameter POM2_BLOOM_THRESHOLD "POM2 bloom threshold" 0.5 0.0 1.0 0.01

#pragma stage vertex
layout(location = 0) in vec4 Position;
layout(location = 1) in vec2 TexCoord;
layout(location = 0) out vec2 vTexCoord;

void main()
{
    gl_Position = params.MVP * Position;
    vTexCoord = TexCoord;
}

#pragma stage fragment
layout(location = 0) in vec2 vTexCoord;
layout(location = 0) out vec4 FragColor;
layout(set = 0, binding = 2) uniform sampler2D Source;

// Beyond the picture is the tube's black border, as on the desktop: a tap
// whose texel centre lies outside the picture brings no light, a bilinear tap
// straddling the edge only its share of the edge texel (before the
// bright-pass), and the weights are not renormalised. Clamping to the edge
// texel gave a line on the picture's edge a halo several times too bright.
vec3 tap(vec2 uv, float threshold)
{
    vec2  size   = params.SourceSize.xy;
    vec2  q      = uv * size;                          // texel k's centre at k + 0.5
    vec2  in2    = clamp(min(q + 0.5, size + 0.5 - q), 0.0, 1.0);
    float inside = in2.x * in2.y;
    if (inside <= 0.0) return vec3(0.0);
    vec3 c = texture(Source, clamp(uv, 0.0, 1.0)).rgb * inside;
    if (threshold < 0.0) return c;
    // Only bright pixels scatter. A hard cut would band as content crosses
    // the threshold, so the low end is a quadratic knee.
    float knee = max(threshold * 0.5, 0.0001);
    float lum  = max(c.r, max(c.g, c.b));
    float soft = clamp(lum - threshold + knee, 0.0, 2.0 * knee);
    float over = max(soft * soft / (4.0 * knee), lum - threshold);
    return c * (over / max(lum, 0.0001));
}

// Weight of Gaussian tap k (k = -4..4; 0 outside).
float gaussW(float k)
{
    k = abs(k);
    if (k < 0.5) return 0.227027;
    if (k < 1.5) return 0.1945946;
    if (k < 2.5) return 0.1216216;
    if (k < 3.5) return 0.054054;
    if (k < 4.5) return 0.016216;
    return 0.0;
}

// The longest step, in texels, the wide path follows. [F] a cost bound; the
// reasons are in the desktop shader.
const float kMaxStepTexels = 8.0;
const int   kMaxHalfTexels = 36;        // floor(4.5 * kMaxStepTexels + 0.5)

// The fragments sit on Source's texel centres (the bloom passes render at
// its size). A step of at most one texel: nine bilinear taps. A longer one:
// each tap is a box as wide as the step, every texel under the nine boxes
// counted by how much of it each covers and read at its centre — nine point
// taps two or more texels apart skipped the texels between them, and the
// halo of a lone line came out striped or as ghost copies (2026-12-05).
vec3 blur(vec2 uv, vec2 stp, float threshold)
{
    float sRaw = length(stp * params.SourceSize.xy);  // texels between two taps
    if (sRaw < 1.001) {
        vec3 acc = tap(uv, threshold) * 0.227027;
        acc += (tap(uv + stp,       threshold) + tap(uv - stp,       threshold)) * 0.1945946;
        acc += (tap(uv + stp * 2.0, threshold) + tap(uv - stp * 2.0, threshold)) * 0.1216216;
        acc += (tap(uv + stp * 3.0, threshold) + tap(uv - stp * 3.0, threshold)) * 0.054054;
        acc += (tap(uv + stp * 4.0, threshold) + tap(uv - stp * 4.0, threshold)) * 0.016216;
        return acc;
    }
    float s     = min(sRaw, kMaxStepTexels);
    vec2  unit  = stp / sRaw;                          // uv of one texel, along the axis
    int   nHalf = int(floor(4.5 * s + 0.5));
    vec3  acc   = vec3(0.0);
    for (int i = 0; i <= 2 * kMaxHalfTexels; ++i) {
        int m = i - nHalf;
        if (m > nHalf) break;
        float a  = float(m) - 0.5;                     // texel m spans [a, b]
        float b  = float(m) + 0.5;
        float ka = floor(a / s + 0.5);                 // the boxes over a and b
        float kb = floor(b / s + 0.5);
        float wt;
        if (ka == kb) {
            wt = gaussW(ka);
        } else {                                       // s > 1: two boxes at most
            float e = (ka + 0.5) * s;
            wt = gaussW(ka) * (e - a) + gaussW(kb) * (b - e);
        }
        acc += tap(uv + unit * float(m), threshold) * (wt / s);
    }
    return acc;
}

// One tap = POM2_BLOOM_RADIUS dots of the 560-dot line whatever the source's
// own width, and the same distance on the SCREEN down the picture, so the
// halo is round at any window size and in every video mode. Past
// kMaxStepTexels on either axis BOTH steps shrink by one factor (computed
// alike in the two legs: their Source has the same size), so the halo stops
// widening round instead of growing down only — as applyBloom does.
float bloomStepXRaw() { return params.POM2_BLOOM_RADIUS / 560.0; }
float bloomStepYRaw()
{
    return bloomStepXRaw() * params.FinalViewportSize.x / max(params.FinalViewportSize.y, 1.0);
}
float bloomStepScale()
{
    float longest = max(bloomStepXRaw() * params.SourceSize.x,
                        bloomStepYRaw() * params.SourceSize.y);
    return longest > kMaxStepTexels ? kMaxStepTexels / longest : 1.0;
}
float bloomStepX() { return bloomStepXRaw() * bloomStepScale(); }
float bloomStepY() { return bloomStepYRaw() * bloomStepScale(); }
