// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450

layout (location = 0) in vec2 uv;
layout (location = 0) out vec4 color;

layout (binding = 0) uniform sampler2D texSampler;
#ifdef REIMAGINED_SSR
layout (binding = 1) uniform sampler2D depthSampler; // the scene's depth (frame generation's copy), render size
#endif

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
    float sun_tint_r, sun_tint_g, sun_tint_b;
    float sun_mode;      // 0: the level's sun (soft shafts); 1: a RAYCAST chip's object, a light source of its own
    // a REFLECTION chip's object: its box on screen (uv), the finish's strength (0: off), round (1) or boxy (0)
    float refl_x0, refl_y0, refl_x1, refl_y1;
    float refl_strength, refl_round;
#ifdef REIMAGINED_SSR
    float refl_plane_z;  // the mirror's front plane, world z (it faces the camera)
    float refl_ssr;      // 1: march the scene depth (a depth copy is bound)
    float refl_pad0, refl_pad1;
    mat4 vp;             // the level's view-projection, uploaded row by row: clip = vec4(p, 1) * vp
    mat4 inv_vp;         // its inverse: world = ndc * inv_vp
#endif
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

// LBP3 Reimagined: a RAYCAST chip's object as a light source, the way realistic games draw one: a small hot core with
// bloom, volumetric shafts streaming out of it that the shapes in front cut (each pixel marches toward the source
// through a light map: the source's disc and bright surfaces, dimmed where the picture is dark), a starburst glare
// and lens-flare ghosts on the line from the source through the screen's centre.
float occluder(vec3 rgb) {
    return 1.0 - smoothstep(0.03, 0.24, luma(rgb)); // dark shapes stand in the light's way
}

vec3 emitter_raycast(vec3 base) {
    vec3 light = vec3(pp.sun_tint_r, pp.sun_tint_g, pp.sun_tint_b);
    vec2 size = vec2(textureSize(texSampler, 0));
    float aspect = size.x / size.y;
    vec2 src = pp.sun_pos;
    float jitter = ign(gl_FragCoord.xy);
    vec2 d = vec2((uv.x - src.x) * aspect, uv.y - src.y);
    float r = length(d);
    float k = pp.sun_intensity;

    // Volumetric shafts.
    float steps = float(max(pp.sun_samples, 4u));
    float radius = 0.05 + 0.06 * pp.sun_scatter;
    float threshold = mix(0.75, 0.5, pp.sun_scatter);
    vec2 step_uv = (src - uv) * (0.92 / steps);
    vec2 at = uv + step_uv * jitter;
    float decay = 1.0, shafts = 0.0;
    float falloff = mix(0.965, 0.988, pp.sun_scatter);
    for (float i = 0.0; i < steps; i += 1.0) {
        at += step_uv;
        if (all(greaterThanEqual(at, vec2(0.0))) && all(lessThanEqual(at, vec2(1.0)))) {
            vec3 s = fetch_linear(at);
            vec2 ds = vec2((at.x - src.x) * aspect, at.y - src.y);
            float disc = exp(-dot(ds, ds) / (radius * radius));
            float lit_map = (1.6 * disc + 0.35 * smoothstep(threshold, 1.0, luma(s))) * (1.0 - 0.9 * occluder(s));
            shafts += decay * lit_map;
        }
        decay *= falloff;
    }
    shafts *= 3.0 / steps;

    // Core and bloom.
    float core = exp(-r * r / 0.00035);
    float bloom = 0.55 * exp(-r * 10.0) + 0.18 * pp.sun_scatter * exp(-r * 3.0);
    // Starburst glare: six long thin streaks and six shorter ones between them.
    float angle = atan(d.y, d.x);
    float star = pow(abs(cos(angle * 3.0)), 80.0) * exp(-r * 4.5) +
                 0.6 * pow(abs(cos(angle * 3.0 + 1.5708)), 140.0) * exp(-r * 7.0);
    // Lens-flare ghosts: soft rings on the line from the source through the centre (only while the source is on
    // screen).
    float on_screen = step(0.0, src.x) * step(src.x, 1.0) * step(0.0, src.y) * step(src.y, 1.0);
    vec3 ghosts = vec3(0.0);
    vec2 axis = vec2(0.5) - src;
    const float ghost_at[4] = float[4](0.45, 0.85, 1.25, 1.7);
    const float ghost_size[4] = float[4](0.035, 0.07, 0.025, 0.11);
    const vec3 ghost_tint[4] = vec3[4](vec3(1.0, 0.6, 0.25), vec3(0.3, 0.8, 1.0), vec3(0.8, 0.4, 1.0), vec3(0.5, 1.0, 0.6));
    for (int g = 0; g < 4; ++g) {
        vec2 c = src + axis * ghost_at[g];
        vec2 dg = vec2((uv.x - c.x) * aspect, uv.y - c.y);
        float rg = length(dg) / ghost_size[g];
        float ring = smoothstep(1.0, 0.7, rg) * (0.35 + 0.65 * smoothstep(0.4, 0.95, rg));
        ghosts += ghost_tint[g] * ring;
    }
    vec3 glow = light * (shafts * 1.2 + core * 3.0 + bloom + star * 0.9) + ghosts * 0.07 * on_screen;
    return base + glow * k;
}

// LBP3 Reimagined: a REFLECTION chip's object gets a mirror finish: inside its outline (an ellipse when it is round,
// else a softly rounded box), the picture above its top edge is reflected down across its face, slightly blurred like
// polished material, strongest near the edge (a Fresnel-like falloff), with a soft gloss highlight.
#ifdef REIMAGINED_SSR
// Screen-space reflections: the world point behind a pixel from the scene depth; the view ray bounced off the
// mirror's front plane (normal toward the camera, +z); marched with growing steps until it passes behind what the
// depth holds there, refined by bisection; the colour there. Only what is on screen can be reflected: a ray that
// leaves the screen or finds nothing returns 0 weight.
vec3 world_at(vec2 at, float depth, bool minus_one_to_one) {
    float z = minus_one_to_one ? depth * 2.0 - 1.0 : depth;
    vec4 w = vec4(at.x * 2.0 - 1.0, 1.0 - at.y * 2.0, z, 1.0) * pp.inv_vp;
    return w.xyz / w.w;
}
vec4 ssr(vec2 at) {
    float d = texture(depthSampler, at).r;
    // which depth convention puts this mirror pixel on its plane (0..1 or -1..1)
    vec3 pa = world_at(at, d, false), pb = world_at(at, d, true);
    bool mo = abs(pb.z - pp.refl_plane_z) < abs(pa.z - pp.refl_plane_z);
    vec3 near_p = world_at(at, mo ? 0.0 : 0.0, mo), far_p = world_at(at, 1.0, mo);
    vec3 view = normalize(far_p - near_p);
    if (abs(view.z) < 1e-4) return vec4(0.0);
    // where the pixel's ray meets the mirror's plane (steadier than the depth itself)
    vec3 p = near_p + view * ((pp.refl_plane_z - near_p.z) / view.z);
    vec3 r = reflect(view, vec3(0.0, 0.0, 1.0));
    float len = 24.0, travelled = 0.0;
    vec3 prev = p;
    for (int i = 0; i < 28; ++i) {
        travelled += len;
        vec3 q = p + r * travelled;
        vec4 c = vec4(q, 1.0) * pp.vp;
        if (c.w <= 1.0) break;
        vec2 s = c.xy / c.w;
        vec2 uq = vec2(s.x * 0.5 + 0.5, 0.5 - s.y * 0.5);
        if (any(lessThan(uq, vec2(0.0))) || any(greaterThan(uq, vec2(1.0)))) break;
        float scene_w = (vec4(world_at(uq, texture(depthSampler, uq).r, mo), 1.0) * pp.vp).w;
        float thickness = 60.0 + len * 1.5;
        if (scene_w < c.w && c.w - scene_w < thickness) {
            // bisect between the last miss and this hit
            vec3 a = prev, b = q;
            for (int k = 0; k < 5; ++k) {
                vec3 m = (a + b) * 0.5;
                vec4 cm = vec4(m, 1.0) * pp.vp;
                vec2 um = vec2(cm.x / cm.w * 0.5 + 0.5, 0.5 - cm.y / cm.w * 0.5);
                float sw = (vec4(world_at(um, texture(depthSampler, um).r, mo), 1.0) * pp.vp).w;
                if (sw < cm.w) b = m; else a = m;
            }
            vec4 cb = vec4(b, 1.0) * pp.vp;
            vec2 ub = vec2(cb.x / cb.w * 0.5 + 0.5, 0.5 - cb.y / cb.w * 0.5);
            vec2 edge = min(ub, 1.0 - ub);
            float fade = smoothstep(0.0, 0.08, min(edge.x, edge.y)) * (1.0 - float(i) / 28.0);
            return vec4(fetch_linear(ub), fade);
        }
        prev = q;
        len *= 1.22;
    }
    return vec4(0.0);
}
#endif

vec3 mirror_finish(vec3 base) {
    vec2 lo = vec2(pp.refl_x0, pp.refl_y0), hi = vec2(pp.refl_x1, pp.refl_y1);
    vec2 box = hi - lo;
    if (box.x <= 1e-4 || box.y <= 1e-4 || any(lessThan(uv, lo)) || any(greaterThan(uv, hi))) return base;
    vec2 q = (uv - lo) / box; // 0..1 across the object
    float mask;
    if (pp.refl_round > 0.5) {
        mask = 1.0 - smoothstep(0.92, 1.0, length(q * 2.0 - 1.0));
    } else {
        vec2 e = min(q, 1.0 - q);
        mask = smoothstep(0.0, 0.04, min(e.x, e.y));
    }
    vec2 texel = 1.0 / vec2(textureSize(texSampler, 0));
    float below = uv.y - lo.y;                       // how far into the face from its top edge
    vec3 polished;
#ifdef REIMAGINED_SSR
    if (pp.refl_ssr > 0.5) {
        // what the mirror sees, from the scene depth; a slightly darker polished base where nothing is found
        vec4 hit = ssr(uv);
        vec3 dim = base * mix(1.0, 0.82, pp.refl_strength);
        polished = mix(dim, hit.rgb, hit.a * pp.refl_strength);
    } else
#endif
    {
        vec2 mirrored = vec2(uv.x, lo.y - below);    // the picture that far above the edge
        vec3 refl = vec3(0.0);
        for (int i = -2; i <= 2; ++i) refl += fetch_linear(clamp(mirrored + vec2(float(i) * 2.0 * texel.x, 0.0), 0.0, 1.0));
        refl *= 0.2;
        float fade = exp(-below / box.y * 2.0);       // strongest near the top edge
        float amount = pp.refl_strength * (0.3 + 0.7 * fade);
        polished = mix(base, refl, amount * 0.85);
    }
    float gloss = exp(-pow((q.x * 0.8 + q.y * 0.5 - 0.42) / 0.1, 2.0)) * 0.22 * pp.refl_strength;
    return mix(base, polished + vec3(gloss), mask);
}

void main() {
    vec4 color_linear = texture(texSampler, uv);
    if (pp.hdr) {
        color = color_linear;
        if (pp.refl_strength > 0.0) {
            color.rgb = mirror_finish(color.rgb);
        }
        if (pp.sun_intensity > 0.0) {
            color.rgb = pp.sun_mode > 0.5 ? emitter_raycast(color.rgb) : sun_raycast(color.rgb);
        }
    } else {
        if (pp.srgb_input) color_linear.rgb = degamma(color_linear.rgb);
        if (pp.refl_strength > 0.0) {
            color_linear.rgb = mirror_finish(color_linear.rgb);
        }
        if (pp.sun_intensity > 0.0) {
            color_linear.rgb = pp.sun_mode > 0.5 ? emitter_raycast(color_linear.rgb) : sun_raycast(color_linear.rgb);
        }
        color = vec4(gamma(color_linear.rgb), color_linear.a);
    }
}
