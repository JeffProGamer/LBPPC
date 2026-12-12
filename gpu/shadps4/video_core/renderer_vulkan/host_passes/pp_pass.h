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
        float sun_tint_r = 1.0f, sun_tint_g = 0.86f, sun_tint_b = 0.62f, sun_pad = 0.0f;
    };
    static_assert(sizeof(Settings) == 56, "post_process.frag push constants");

    void Create(vk::Device device, vk::Format surface_format);

    void Render(vk::CommandBuffer cmdbuf, vk::ImageView input, vk::Extent2D input_size,
                Frame& output, Settings settings);

private:
    vk::UniquePipeline pipeline{};
    vk::UniquePipelineLayout pipeline_layout{};
    vk::UniqueDescriptorSetLayout desc_set_layout{};
    vk::UniqueSampler sampler{};
};

} // namespace Vulkan::HostPasses
