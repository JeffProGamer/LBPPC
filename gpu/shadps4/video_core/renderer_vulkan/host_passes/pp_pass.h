//  SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
//  SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>
#include "common/types.h"
#include "video_core/renderer_vulkan/vk_common.h"

namespace Vulkan {
class Frame;
}

namespace Vulkan::HostPasses {

class PostProcessingPass {
public:
    struct Settings {
        float gamma = 1.0f;
        u32 hdr = 0;
        u32 srgb_input = 0;
        u32 sdr_on_hdr = 0; // bbport: SDR swapchain on a display Windows runs in HDR
        // LBP3 Reimagined: the sun raycast (post_process.frag; lbp3_reimagined.h SunPass). intensity 0: off.
        float sun_x = 0.0f, sun_y = 0.0f;
        float sun_intensity = 0.0f;
        float sun_scatter = 0.0f;
        float sun_softness = 0.0f;
        u32 sun_samples = 0;
        float sun_tint_r = 1.0f, sun_tint_g = 0.86f, sun_tint_b = 0.62f;
        float sun_mode = 0.0f; // 1: a RAYCAST chip's object is the light source (post_process.frag emitter_raycast)
        // LBP3 Reimagined: a REFLECTION chip's object (post_process.frag mirror_finish): its uv box, strength (0: off),
        // round (an ellipse) or boxy
        float refl_x0 = 0.0f, refl_y0 = 0.0f, refl_x1 = 0.0f, refl_y1 = 0.0f;
        float refl_strength = 0.0f, refl_round = 0.0f;
        // LBP3 Reimagined: the colour the sun pass's contact shadows darken toward (0,0,0: plain darkening)
        float sun_shadow_r = 0.0f, sun_shadow_g = 0.0f, sun_shadow_b = 0.0f;
        // LBP3 Reimagined SSR (post_process_ssr only): the mirror's front plane (world z), 1 to march the scene depth,
        // the level's view-projection and its inverse (row-major: clip = M * (x, y, z, 1))
        float refl_plane_z = 0.0f, refl_ssr = 0.0f;
        float has_hudless = 0.0f; // 1: the frame before its UI is bound (the effects leave the UI alone)
        float refl_debug = 0.0f; // 2: the diagnostic picture
        float pad0 = 0.0f;       // the matrices start on 16 bytes, as std430 places a mat4
        float vp[16]{}, inv_vp[16]{};
    };
    static_assert(sizeof(Settings) == 240, "post_process.frag push constants");
    static_assert(offsetof(Settings, vp) == 112, "post_process.frag: vp sits at 112 (16-byte aligned mat4)");
    /// The block the variant without SSR declares (everything before the matrices' plane / flags).
    static constexpr u32 BaseSettingsSize = 92;
    static_assert(offsetof(Settings, refl_plane_z) == BaseSettingsSize, "the SSR fields follow the base block");

    /// `ssr`: the variant with screen-space reflections (the device allows a 224-byte push constant block).
    void Create(vk::Device device, vk::Format surface_format, bool ssr = false);

    /// `depth`: the scene depth (General layout) for SSR, or null. `hudless`: the same frame before the game's UI
    /// (shader-read layout), or null.
    void Render(vk::CommandBuffer cmdbuf, vk::ImageView input, vk::Extent2D input_size,
                Frame& output, Settings settings, vk::ImageView depth = {}, vk::ImageView hudless = {},
                vk::ImageView unscaled = {});
    // `unscaled`: the frame itself before upscaling (the size of `hudless`): where the two differ is the UI.

    [[nodiscard]] bool HasSsr() const noexcept {
        return has_ssr;
    }

private:
    vk::UniquePipeline pipeline{};
    vk::UniquePipelineLayout pipeline_layout{};
    vk::UniqueDescriptorSetLayout desc_set_layout{};
    vk::UniqueSampler sampler{};
    bool has_ssr = false;
    u32 push_size = 0;
};

} // namespace Vulkan::HostPasses
