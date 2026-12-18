// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450

layout (location = 0) in vec2 uv;
layout (location = 0) out vec4 color;

layout (binding = 0) uniform sampler2D texSampler;
#ifdef REIMAGINED_SSR
layout (binding = 1) uniform sampler2D depthSampler; // the scene's depth (frame generation's copy), render size
layout (binding = 2) uniform sampler2D hudlessSampler; // the same frame before the game's UI (frame generation's copy)
layout (binding = 3) uniform sampler2D unscaledSampler; // this frame before upscaling (the copy's size)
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
    // the colour the sun pass's contact shadows darken toward (0,0,0: plain darkening)
    float sun_shadow_r, sun_shadow_g, sun_shadow_b;
#ifdef REIMAGINED_SSR
    float refl_plane_z;  // the mirror's front plane, world z (it faces the camera)
    float refl_ssr;      // 1: march the scene depth (a depth copy is bound)
    float has_hudless;   // 1: hudlessSampler holds this frame without its UI
    float refl_debug;    // 2: a diagnostic picture (reimagined_refl_debug.txt): red where the mirror's rays hit, the
                         // world grid the depth gives in green/blue (straight, still bands when depth and camera agree)
    float pad0;          // pp_pass.h Settings::pad0: the matrices start at 112
    mat4 vp;            // the level's view-projection, uploaded row by row: clip = vec4(p, 1) * vp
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

// LBP3 Reimagined: the game's scene without its UI (menus, Popit, prompts, the HUD) where frame generation captured
// it, else the finished frame; the effects read the scene through this, so the UI is never reflected or lit.
vec3 scene_linear(vec2 at) {
#ifdef REIMAGINED_SSR
    if (pp.has_hudless > 0.5) {
        vec3 rgb = texture(hudlessSampler, at).rgb;
        return pp.srgb_input ? degamma(rgb) : rgb;
    }
#endif
    return fetch_linear(at);
}

// How much of this pixel is the game's UI: where the frame and its copy before the UI differ (widened by a pixel,
// so anti-aliased edges count too). 0 without the copy.
float ui_amount() {
#ifdef REIMAGINED_SSR
    if (pp.has_hudless > 0.5) {
        // the frame and its copy without UI, both before upscaling (the same size): identical outside the UI, so even
        // faint, see-through UI (the Popit's panels) differs; a pixel and its 8 neighbours (the UI's soft edges)
        vec2 texel = 1.0 / vec2(textureSize(unscaledSampler, 0));
        float diff = 0.0;
        for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x) {
                vec2 at = uv + vec2(x, y) * texel * 1.5;
                vec3 d = abs(texture(unscaledSampler, at).rgb - texture(hudlessSampler, at).rgb);
                diff = max(diff, max(d.r, max(d.g, d.b)));
            }
        return smoothstep(1.0 / 255.0, 4.0 / 255.0, diff);
    }
#endif
    return 0.0;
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
            shafts += decay * smoothstep(threshold, 1.0, luma(scene_linear(at)));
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
        vec3 s = scene_linear(uv + dir * reach * t);
        occlusion += smoothstep(0.08, 0.5, base_l - luma(s)) * (1.0 - t * mix(0.9, 0.4, pp.sun_softness));
    }
    occlusion = clamp(occlusion / float(shadow_steps), 0.0, 1.0) * mix(0.45, 0.25, pp.sun_softness);

    // shadowed pixels darken toward the shadow tint (black: the plain darkening), not just toward black
    vec3 shade = mix(vec3(1.0), vec3(pp.sun_shadow_r, pp.sun_shadow_g, pp.sun_shadow_b), occlusion * min(pp.sun_intensity, 1.0));
    vec3 lit = base * shade;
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
            vec3 s = scene_linear(at);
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
    // The light belongs to the game's picture: as its object leaves the view, the whole effect fades out (no glare
    // shining in from the edge of the screen for a light that is not in view).
    float inside = min(min(src.x, 1.0 - src.x), min(src.y, 1.0 - src.y));
    float in_view = smoothstep(-0.06, 0.03, inside);
    vec3 glow = light * (shafts * 1.2 + core * 3.0 + bloom + star * 0.9) + ghosts * 0.07 * on_screen;
    return base + glow * k * in_view;
}

// LBP3 Reimagined: a REFLECTION chip's object gets a mirror finish: inside its outline (an ellipse when it is round,
// else a softly rounded box), the picture above its top edge is reflected down across its face, slightly blurred like
// polished material, strongest near the edge (a Fresnel-like falloff), with a soft gloss highlight.
#ifdef REIMAGINED_SSR
// Screen-space reflections: the world point behind a pixel from the scene depth; the view ray bounced off the
// mirror's front plane (normal toward the camera, +z); marched with growing steps until it passes behind what the
// depth holds there, refined by bisection; the colour there. Only what is on screen can be reflected: a ray that
// leaves the screen or finds nothing returns 0 weight.
// The depth buffer's format, chosen once per frame (choose_depth_mode): 0: z = d, 1: z = 2d - 1 (the PS4's usual
// viewport), 2: z = 1 - d, 3: z = 1 - 2d (reversed). The convention argument below is kept for the probes.
int g_depth_mode = 1;
float ndc_z(float d) {
    return g_depth_mode == 0 ? d : g_depth_mode == 1 ? d * 2.0 - 1.0 : g_depth_mode == 2 ? 1.0 - d : 1.0 - 2.0 * d;
}
vec3 world_at(vec2 at, float depth, bool minus_one_to_one) {
    float z = ndc_z(depth);
    vec4 w = vec4(at.x * 2.0 - 1.0, 1.0 - at.y * 2.0, z, 1.0) * pp.inv_vp;
    return w.xyz / w.w;
}
vec4 ssr_ray(vec3 p, vec3 r, float jitter, bool mo, float face_z);
// Which format puts the mirror's own face where its object is: five points across the mirror (the same for every
// pixel, so the whole frame agrees).
void choose_depth_mode() {
    vec2 lo = vec2(pp.refl_x0, pp.refl_y0), hi = vec2(pp.refl_x1, pp.refl_y1);
    const vec2 pts[5] = vec2[5](vec2(0.5), vec2(0.25, 0.3), vec2(0.75, 0.3), vec2(0.25, 0.7), vec2(0.75, 0.7));
    float best = 1e30;
    int best_mode = 1;
    for (int m = 0; m < 4; ++m) {
        g_depth_mode = m;
        float err = 0.0;
        for (int i = 0; i < 5; ++i) {
            vec2 at = clamp(mix(lo, hi, pts[i]), vec2(0.0), vec2(1.0));
            vec3 w = world_at(at, texture(depthSampler, at).r, false);
            float e = abs(w.z - pp.refl_plane_z);
            err += (e == e) ? min(e, 1e6) : 1e6; // NaN: the format does not fit
        }
        if (err < best) { best = err; best_mode = m; }
    }
    g_depth_mode = best_mode;
}
vec4 ssr(vec2 at) {
    choose_depth_mode(); // only mirror pixels pay for it
    // The PS4's depth is 0..1 (as Vulkan's). Not guessed per pixel: a glass mirror holds the depth of what is behind
    // it, and a per-pixel guess flipped between conventions there (blotches).
    const bool mo = false;
    // two points on the pixel's ray (mid depths: safe with reversed or infinite depth), ordered away from the camera
    vec3 near_p = world_at(at, 0.25, mo), far_p = world_at(at, 0.75, mo);
    if ((vec4(far_p, 1.0) * pp.vp).w < (vec4(near_p, 1.0) * pp.vp).w) { vec3 t = near_p; near_p = far_p; far_p = t; }
    vec3 view = normalize(far_p - near_p);
    if (abs(view.z) < 1e-4) return vec4(0.0);
    // The mirror's real front face: the depth here when it lies near the object's plane (an opaque or glass object
    // writes its depth; the object's origin is its middle, not its face), else the object's plane. Starting on the
    // face keeps the rays from finding the face itself.
    vec3 surface = world_at(at, texture(depthSampler, at).r, mo);
    float face_z = abs(surface.z - pp.refl_plane_z) < 600.0 ? surface.z : pp.refl_plane_z;
    vec3 p = near_p + view * ((face_z - near_p.z) / view.z);
    vec3 r = reflect(view, vec3(0.0, 0.0, -sign(view.z)));  // the face toward the camera
    // two rays per pixel with opposite per-pixel offsets on the first step (interleaved gradient noise), averaged:
    // step banding becomes fine grain, and half of it cancels
    float jitter = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    vec4 h1 = ssr_ray(p, r, jitter, mo, face_z), h2 = ssr_ray(p, r, fract(jitter + 0.5), mo, face_z);
    float w = h1.a + h2.a;
    if (w <= 0.0) return vec4(0.0);
    return vec4((h1.rgb * h1.a + h2.rgb * h2.a) / w, w * 0.5);
}

vec4 ssr_ray(vec3 p, vec3 r, float jitter, bool mo, float face_z) {
    float len = 12.0, travelled = 4.0 + jitter * 12.0;
    vec3 prev = p;
    for (int i = 0; i < 40; ++i) {
        travelled += len;
        vec3 q = p + r * travelled;
        vec4 c = vec4(q, 1.0) * pp.vp;
        if (c.w <= 1.0) break;
        vec2 s = c.xy / c.w;
        vec2 uq = vec2(s.x * 0.5 + 0.5, 0.5 - s.y * 0.5);
        if (any(lessThan(uq, vec2(0.0))) || any(greaterThan(uq, vec2(1.0)))) break;
        vec3 scene_p = world_at(uq, texture(depthSampler, uq).r, mo);
        // the mirror's own face is not something it reflects
        bool self_hit = abs(scene_p.z - face_z) < 40.0 && uq.x >= pp.refl_x0 && uq.x <= pp.refl_x1 &&
                        uq.y >= pp.refl_y0 && uq.y <= pp.refl_y1;
        float scene_w = (vec4(scene_p, 1.0) * pp.vp).w;
        float thickness = 40.0 + len;
        if (!self_hit && scene_w < c.w && c.w - scene_w < thickness) {
            // bisect between the last miss and this hit
            vec3 a = prev, b = q;
            for (int k = 0; k < 6; ++k) {
                vec3 m = (a + b) * 0.5;
                vec4 cm = vec4(m, 1.0) * pp.vp;
                vec2 um = vec2(cm.x / cm.w * 0.5 + 0.5, 0.5 - cm.y / cm.w * 0.5);
                float sw = (vec4(world_at(um, texture(depthSampler, um).r, mo), 1.0) * pp.vp).w;
                if (sw < cm.w) b = m; else a = m;
            }
            vec4 cb = vec4(b, 1.0) * pp.vp;
            vec2 ub = vec2(cb.x / cb.w * 0.5 + 0.5, 0.5 - cb.y / cb.w * 0.5);
            vec2 edge = min(ub, 1.0 - ub);
            // fade at the screen edges, with distance, and where the hit is a thick guess rather than a surface
            float sw_b = (vec4(world_at(ub, texture(depthSampler, ub).r, mo), 1.0) * pp.vp).w;
            float sure = 1.0 - smoothstep(0.3, 1.0, abs(cb.w - sw_b) / thickness);
            float fade = smoothstep(0.0, 0.12, min(edge.x, edge.y)) * (1.0 - smoothstep(20.0, 40.0, float(i))) * sure;
            // a small cross of taps around the hit: polished, not grainy
            vec2 tx = 1.5 / vec2(textureSize(texSampler, 0));
            vec3 col = scene_linear(ub) * 0.4 +
                       (scene_linear(clamp(ub + vec2(tx.x, 0.0), 0.0, 1.0)) + scene_linear(clamp(ub - vec2(tx.x, 0.0), 0.0, 1.0)) +
                        scene_linear(clamp(ub + vec2(0.0, tx.y), 0.0, 1.0)) + scene_linear(clamp(ub - vec2(0.0, tx.y), 0.0, 1.0))) * 0.15;
            return vec4(col, fade);
        }
        prev = q;
        len *= 1.14;
    }
    return vec4(0.0);
}
#endif

#ifdef REIMAGINED_SSR
// Diagnostic views of one ray (reimagined_refl_debug.txt "debug3".."debug6"):
// 3: the reflected direction (rgb = r * 0.5 + 0.5); 4: red = the face from depth (not the object's plane), green =
// how far the depth is from the plane (/600), blue = the view looks toward -z; 5: where the ray is on screen after
// 400 units (red/green = uv, blue = in front of the camera); 6: red = the ray ever passed behind the depth, green =
// within the thickness, blue = it left the screen.
vec3 ssr_probe(vec2 at, int mode) {
    const bool mo = false;
    vec3 near_p = world_at(at, 0.25, mo), far_p = world_at(at, 0.75, mo);
    if ((vec4(far_p, 1.0) * pp.vp).w < (vec4(near_p, 1.0) * pp.vp).w) { vec3 t = near_p; near_p = far_p; far_p = t; }
    vec3 view = normalize(far_p - near_p);
    vec3 surface = world_at(at, texture(depthSampler, at).r, mo);
    bool from_depth = abs(surface.z - pp.refl_plane_z) < 600.0;
    float face_z = from_depth ? surface.z : pp.refl_plane_z;
    vec3 p = near_p + view * ((face_z - near_p.z) / view.z);
    vec3 r = reflect(view, vec3(0.0, 0.0, -sign(view.z)));
    if (mode == 3) return r * 0.5 + 0.5;
    if (mode == 4) return vec3(from_depth ? 1.0 : 0.0, clamp(abs(surface.z - pp.refl_plane_z) / 600.0, 0.0, 1.0), view.z < 0.0 ? 1.0 : 0.0);
    if (mode == 5) {
        vec4 c = vec4(p + r * 400.0, 1.0) * pp.vp;
        vec2 u = vec2(c.x / c.w * 0.5 + 0.5, 0.5 - c.y / c.w * 0.5);
        return vec3(clamp(u, 0.0, 1.0), c.w > 1.0 ? 1.0 : 0.0);
    }
    float behind = 0.0, within = 0.0, left = 0.0, len = 12.0, travelled = 4.0;
    for (int i = 0; i < 40; ++i) {
        travelled += len;
        vec4 c = vec4(p + r * travelled, 1.0) * pp.vp;
        if (c.w <= 1.0) { left = 0.5; break; }
        vec2 u = vec2(c.x / c.w * 0.5 + 0.5, 0.5 - c.y / c.w * 0.5);
        if (any(lessThan(u, vec2(0.0))) || any(greaterThan(u, vec2(1.0)))) { left = 1.0; break; }
        float sw = (vec4(world_at(u, texture(depthSampler, u).r, mo), 1.0) * pp.vp).w;
        if (sw < c.w) { behind = 1.0; if (c.w - sw < 40.0 + len) within = 1.0; }
        len *= 1.14;
    }
    return vec3(behind, within, left);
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
        for (int i = -2; i <= 2; ++i) refl += scene_linear(clamp(mirrored + vec2(float(i) * 2.0 * texel.x, 0.0), 0.0, 1.0));
        refl *= 0.2;
        float fade = exp(-below / box.y * 2.0);       // strongest near the top edge
        float amount = pp.refl_strength * (0.3 + 0.7 * fade);
        polished = mix(base, refl, amount * 0.85);
    }
    float gloss = exp(-pow((q.x * 0.8 + q.y * 0.5 - 0.42) / 0.1, 2.0)) * 0.22 * pp.refl_strength;
    return mix(base, polished + vec3(gloss), mask);
}

// The REFLECTION finish and the RAYCAST light on the scene; the game's UI is left exactly as it was drawn.
vec3 reimagined(vec3 base) {
#ifdef REIMAGINED_SSR
    if (pp.refl_debug > 1.5 && pp.refl_ssr > 0.5) {
        choose_depth_mode();
        vec3 wp = world_at(uv, texture(depthSampler, uv).r, false);
        vec2 lo = vec2(pp.refl_x0, pp.refl_y0), hi = vec2(pp.refl_x1, pp.refl_y1);
        bool in_mirror = all(greaterThanEqual(uv, lo)) && all(lessThanEqual(uv, hi));
        float hit = in_mirror ? ssr(uv).a : 0.0;
        if (in_mirror && pp.refl_debug > 2.5) return ssr_probe(uv, int(pp.refl_debug + 0.5));
        if (in_mirror) return vec3(hit, 0.0, 0.0); // red: the rays found something, black: they did not
        return vec3(0.0, fract(wp.x / 400.0) * 0.7, fract(wp.y / 400.0) * 0.7);
    }
#endif
    if (pp.refl_strength <= 0.0 && pp.sun_intensity <= 0.0) return base;
    float ui = ui_amount();
    if (ui >= 1.0) return base;
    vec3 lit = base;
    if (pp.refl_strength > 0.0) lit = mirror_finish(lit);
    if (pp.sun_intensity > 0.0) lit = pp.sun_mode > 0.5 ? emitter_raycast(lit) : sun_raycast(lit);
    return mix(lit, base, ui);
}

void main() {
    vec4 color_linear = texture(texSampler, uv);
    if (pp.hdr) {
        color = color_linear;
        color.rgb = reimagined(color.rgb);
    } else {
        if (pp.srgb_input) color_linear.rgb = degamma(color_linear.rgb);
        color_linear.rgb = reimagined(color_linear.rgb);
        color = vec4(gamma(color_linear.rgb), color_linear.a);
    }
}
