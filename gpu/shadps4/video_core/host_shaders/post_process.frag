// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450

layout (location = 0) in vec2 uv;
layout (location = 0) out vec4 color;

layout (binding = 0) uniform sampler2D texSampler;

layout (push_constant) uniform settings {
    float gamma;
    bool hdr;
    bool srgb_input;
    uint sdr_on_hdr;     // read by the presenter, not here (keeps the C++ Settings layout)
    // LBP3 Reimagined: screen-space sun raycast (pp_pass.h Settings; lbp3_reimagined.h SunPass)
    vec2 sun_pos;        // the sun on screen, in uv (may lie outside 0..1)
    float sun_intensity; // 0: the pass is off and costs one branch
    float sun_scatter;   // haze the shafts scatter in
    float sun_softness;  // shadow softness
    uint sun_samples;    // ray-march steps: 16 / 32 / 64
    // the light's colour: the level's SunColor when the pass follows the level (floats: a vec4 would align to 48)
    float sun_tint_r, sun_tint_g, sun_tint_b, sun_pad;
} pp;

const float cutoff = 0.0031308, a = 1.055, b = 0.055, d = 12.92;
vec3 gamma(vec3 rgb) {
    return mix(
        a * pow(rgb, vec3(1.0 / (2.4 + 1.0 - pp.gamma))) - b,
        d * rgb / pp.gamma,
        lessThan(rgb, vec3(cutoff))
    );
}

// Exact inverse of gamma() at unit gamma, for buffers that are sRGB encoded but must be sampled
// through a UNORM view because Vulkan has no sRGB variant of the 10-bit format.
vec3 degamma(vec3 rgb) {
    return mix(
        pow(max(rgb + b, 0.0) / a, vec3(2.4)),
        rgb / d,
        lessThan(rgb, vec3(d * cutoff))
    );
}

vec3 fetch_linear(vec2 at) {
    vec3 rgb = texture(texSampler, at).rgb;
    return pp.srgb_input ? degamma(rgb) : rgb;
}

float luma(vec3 rgb) {
    return dot(rgb, vec3(0.2126, 0.7152, 0.0722));
}

// Interleaved gradient noise: one jitter per pixel, so 16 steps read as soft grain instead of bands.
float ign(vec2 pixel) {
    return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
}

// LBP3 Reimagined: light shafts (crepuscular rays) from bright, open parts of the picture toward the sun, warm haze
// around it, and soft shadows cast away from it by the darker shapes between a pixel and the sun. Screen space only:
// it reads the finished frame, never the game's memory.
vec3 sun_raycast(vec3 base) {
    vec3 sun_color = vec3(pp.sun_tint_r, pp.sun_tint_g, pp.sun_tint_b);
    vec2 size = vec2(textureSize(texSampler, 0));
    float jitter = ign(gl_FragCoord.xy);
    vec2 to_sun = pp.sun_pos - uv;
    float steps = float(max(pp.sun_samples, 4u));

    // Shafts: march toward the sun; every bright sample along the way lights this pixel, fading with distance.
    float threshold = mix(0.72, 0.45, pp.sun_scatter);
    vec2 step_uv = to_sun * (0.85 / steps);
    float decay = 1.0, shafts = 0.0;
    float falloff = mix(0.955, 0.985, pp.sun_scatter);
    vec2 at = uv + step_uv * jitter;
    for (float i = 0.0; i < steps; i += 1.0) {
        at += step_uv;
        if (any(lessThan(at, vec2(0.0))) || any(greaterThan(at, vec2(1.0)))) {
            shafts += decay * 0.6; // past the edge: open sky
        } else {
            shafts += decay * smoothstep(threshold, 1.0, luma(fetch_linear(at)));
        }
        decay *= falloff;
    }
    shafts *= 2.2 / steps;

    // Haze: a warm glow that grows toward the sun.
    float aspect = size.x / size.y;
    float dist = length(vec2(to_sun.x * aspect, to_sun.y));
    float haze = pp.sun_scatter * 0.35 * exp(-dist * 2.2);

    // Soft shadows: a short march toward the sun; a sample much darker than this pixel is a shape in the light's
    // way. Softness widens the march and evens out the result.
    float reach = mix(0.010, 0.045, pp.sun_softness);
    vec2 dir = dist > 1e-4 ? to_sun / max(length(to_sun), 1e-4) : vec2(0.0);
    float base_l = luma(base);
    int shadow_steps = int(clamp(steps / 4.0, 4.0, 16.0));
    float occlusion = 0.0;
    for (int i = 1; i <= shadow_steps; ++i) {
        float t = (float(i) - jitter) / float(shadow_steps);
        vec3 s = fetch_linear(uv + dir * reach * t);
        occlusion += smoothstep(0.08, 0.5, base_l - luma(s)) * (1.0 - t * mix(0.9, 0.4, pp.sun_softness));
    }
    occlusion = clamp(occlusion / float(shadow_steps), 0.0, 1.0) * mix(0.45, 0.25, pp.sun_softness);

    vec3 lit = base * (1.0 - occlusion * min(pp.sun_intensity, 1.0));
    lit += sun_color * (shafts * pp.sun_intensity + haze * pp.sun_intensity);
    return lit;
}

void main() {
    vec4 color_linear = texture(texSampler, uv);
    if (pp.hdr) {
        color = color_linear;
        if (pp.sun_intensity > 0.0) {
            color.rgb = sun_raycast(color.rgb);
        }
    } else {
        if (pp.srgb_input) color_linear.rgb = degamma(color_linear.rgb);
        if (pp.sun_intensity > 0.0) {
            color_linear.rgb = sun_raycast(color_linear.rgb);
        }
        color = vec4(gamma(color_linear.rgb), color_linear.a);
    }
}
