// SXC: the scene's depth for the models' depth-based opacity (kb: model-uber-shader). Retail fades a batch where it
// comes close to what lies behind it (soft intersections: fog, clouds and spell effects meeting the ground), reading
// the scene's depth; our model shader does the same. At the frame's first depth-faded batch the open pass ends
// (frame::BeginEffect), Shaders/SceneDepth.comp copies the depth buffer into an R32F image, and the pass resumes; the
// batches read it through set 2 (Model.frag's DEPTH build). Once a frame, only in frames with such a batch. Separate from
// the water's scene copy, whose first copy of a frame also drives the water's and the liquid windows' own work.
#pragma once

#include "Engine/Source/Gx/CGxDeviceVulkan/Vulkan/Vk.hpp"

#include <cstdint>

namespace gxvk::vk::scenedepth
{
    /// The copy, once per frame (later calls the same frame answer as the first). False: nothing to copy yet, or the
    /// device can't; the batch draws without the fade.
    bool Copy();

    /// Set 2 of the depth-faded model pipelines (made on first need; null when it can't be).
    VkDescriptorSetLayout SetLayout();

    /// This frame's set 2, or null when the depth wasn't copied this frame.
    VkDescriptorSet FrameSet(uint32_t slot, uint64_t serial);

    const char* Status();

    /// After the device is idle.
    void Shutdown();
}
