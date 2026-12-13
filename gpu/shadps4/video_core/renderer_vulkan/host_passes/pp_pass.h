//  SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
//  SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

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
        // LBP3 Reimagined SSR (post_process_ssr only): the mirror's front plane (world z), 1 to march the scene depth,
        // the level's view-projection and its inverse (row-major: clip = M * (x, y, z, 1))
        float refl_plane_z = 0.0f, refl_ssr = 0.0f, refl_pad0 = 0.0f, refl_pad1 = 0.0f;
        float vp[16]{}, inv_vp[16]{};
    };
    static_assert(sizeof(Settings) == 224, "post_process.frag push constants");
    /// The block the variant without SSR declares (everything before the matrices' plane / flags).
    static constexpr u32 BaseSettingsSize = 80;

    /// `ssr`: the variant with screen-space reflections (the device allows a 224-byte push constant block).
    void Create(vk::Device device, vk::Format surface_format, bool ssr = false);

    /// `depth`: the scene depth (General layout) for SSR, or null.
    void Render(vk::CommandBuffer cmdbuf, vk::ImageView input, vk::Extent2D input_size,
                Frame& output, Settings settings, vk::ImageView depth = {});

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
