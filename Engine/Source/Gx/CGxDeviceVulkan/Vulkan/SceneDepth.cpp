// SXC: the scene's depth for the models' depth-based opacity (Vulkan/SceneDepth.hpp).
#include "Engine/Source/Gx/CGxDeviceVulkan/Vulkan/SceneDepth.hpp"

#include "Engine/Source/Gx/CGxDeviceVulkan/Vulkan/Context.hpp"
#include "Engine/Source/Gx/CGxDeviceVulkan/Vulkan/Frame.hpp"
#include "Engine/Source/Gx/CGxDeviceVulkan/Vulkan/Loader.hpp"
#include "Engine/Source/Gx/CGxDeviceVulkan/Vulkan/Log.hpp"
#include "Engine/Source/Gx/CGxDeviceVulkan/Vulkan/Memory.hpp"
#include "Engine/Source/Gx/CGxDeviceVulkan/Vulkan/Pipelines.hpp"

#include "Engine/Source/Gx/CGxDeviceVulkan/Shaders/ModelSpirv.inc"

#include <cstdio>

namespace
{
    namespace context = gxvk::vk::context;
    namespace frame   = gxvk::vk::frame;
    namespace loader  = gxvk::vk::loader;
    namespace memory  = gxvk::vk::memory;

    using gxvk::log::Write;
    using gxvk::log::Debug;
    using gxvk::log::Error;
    using gxvk::vk::ResultName;

    constexpr uint32_t kSlots  = frame::kFramesInFlight;
    constexpr VkFormat kFormat = VK_FORMAT_R32_SFLOAT;

    struct Push
    {
        int32_t size[2];
    };

    struct Slot
    {
        VkDescriptorSet copySet  = VK_NULL_HANDLE;   ///< the compute copy's: the target's depth, our image
        VkDescriptorSet drawSet  = VK_NULL_HANDLE;   ///< the batches' set 2: our image
        VkImageView     drawView = VK_NULL_HANDLE;   ///< the view drawSet names (written again when the image is remade)
        uint64_t        copied   = 0;                ///< the frame serial of this slot's copy
    };

    struct State
    {
        bool                  ready  = false;
        bool                  failed = false;
        VkDevice              device = nullptr;
        const loader::Device* dapi   = nullptr;

        VkShaderModule        comp       = VK_NULL_HANDLE;
        VkDescriptorSetLayout copyLayout = VK_NULL_HANDLE;
        VkDescriptorSetLayout drawLayout = VK_NULL_HANDLE;
        VkPipelineLayout      pipeLayout = VK_NULL_HANDLE;
        VkPipeline            pipeline   = VK_NULL_HANDLE;
        VkDescriptorPool      pool       = VK_NULL_HANDLE;
        VkSampler             nearest    = VK_NULL_HANDLE;
        Slot                  slots[kSlots];

        VkImage       image  = VK_NULL_HANDLE;
        VkImageView   view   = VK_NULL_HANDLE;
        memory::Block block;
        VkExtent2D    extent = { 0, 0 };
        VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
        uint64_t      lastUsed = 0;

        uint64_t   lastTry  = 0;    ///< the serial of the last attempt (one a frame and target size)
        bool       lastOk   = false;
        VkExtent2D lastExtent = { 0, 0 };   ///< the target's size at the last attempt
        VkExtent2D logged     = { 0, 0 };   ///< the last size written to the log

        char status[160] = "not copied yet";
    };
    State s;

    void SetStatus(const char* text)
    {
        std::snprintf(s.status, sizeof s.status, "%s", text);
    }

    bool Check(VkResult r, const char* what)
    {
        if (r == VK_SUCCESS) return true;
        Write(Error, "vulkan: scene depth: %s failed: %s", what, ResultName(r));
        s.failed = true;
        return false;
    }

    void Barrier(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspects, VkImageLayout from, VkImageLayout to,
                 VkPipelineStageFlags srcStage, VkAccessFlags srcAccess, VkPipelineStageFlags dstStage, VkAccessFlags dstAccess)
    {
        VkImageMemoryBarrier b = {};
        b.sType                       = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        b.srcAccessMask               = srcAccess;
        b.dstAccessMask               = dstAccess;
        b.oldLayout                   = from;
        b.newLayout                   = to;
        b.srcQueueFamilyIndex         = VK_QUEUE_FAMILY_IGNORED;
        b.dstQueueFamilyIndex         = VK_QUEUE_FAMILY_IGNORED;
        b.image                       = image;
        b.subresourceRange.aspectMask = aspects;
        b.subresourceRange.levelCount = 1;
        b.subresourceRange.layerCount = 1;
        s.dapi->CmdPipelineBarrier(cmd, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &b);
    }

    void DestroyImage()
    {
        if (s.view != VK_NULL_HANDLE) s.dapi->DestroyImageView(s.device, s.view, nullptr);
        if (s.image != VK_NULL_HANDLE) s.dapi->DestroyImage(s.device, s.image, nullptr);
        memory::Free(s.block);
        s.view   = VK_NULL_HANDLE;
        s.image  = VK_NULL_HANDLE;
        s.block  = memory::Block();
        s.extent = { 0, 0 };
        s.layout = VK_IMAGE_LAYOUT_UNDEFINED;
    }

    /// Our image at the target's size; another size remakes it once the frames that used it are done.
    bool EnsureImage(VkExtent2D extent)
    {
        if (s.image != VK_NULL_HANDLE && s.extent.width == extent.width && s.extent.height == extent.height) return true;
        if (s.image != VK_NULL_HANDLE)
        {
            if (s.lastUsed) frame::WaitSerial(s.lastUsed);
            DestroyImage();
        }

        VkImageCreateInfo info = {};
        info.sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        info.imageType     = VK_IMAGE_TYPE_2D;
        info.format        = kFormat;
        info.extent        = VkExtent3D{ extent.width, extent.height, 1 };
        info.mipLevels     = 1;
        info.arrayLayers   = 1;
        info.samples       = VK_SAMPLE_COUNT_1_BIT;
        info.tiling        = VK_IMAGE_TILING_OPTIMAL;
        info.usage         = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        info.sharingMode   = VK_SHARING_MODE_EXCLUSIVE;
        info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (!Check(s.dapi->CreateImage(s.device, &info, nullptr, &s.image), "vkCreateImage")) return false;
        VkMemoryRequirements req = {};
        s.dapi->GetImageMemoryRequirements(s.device, s.image, &req);
        if (!memory::Allocate(req, memory::Where::DeviceLocal, s.block))
        {
            Write(Error, "vulkan: scene depth: no device memory for a %ux%u image", extent.width, extent.height);
            s.dapi->DestroyImage(s.device, s.image, nullptr);
            s.image  = VK_NULL_HANDLE;
            s.failed = true;
            return false;
        }
        VkImageViewCreateInfo view = {};
        view.sType                       = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view.image                       = s.image;
        view.viewType                    = VK_IMAGE_VIEW_TYPE_2D;
        view.format                      = kFormat;
        view.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        view.subresourceRange.levelCount = 1;
        view.subresourceRange.layerCount = 1;
        if (!Check(s.dapi->BindImageMemory(s.device, s.image, s.block.memory, s.block.offset), "vkBindImageMemory")
            || !Check(s.dapi->CreateImageView(s.device, &view, nullptr, &s.view), "vkCreateImageView"))
        {
            DestroyImage();
            return false;
        }
        s.extent = extent;
        s.layout = VK_IMAGE_LAYOUT_UNDEFINED;
        return true;
    }

    VkDescriptorSetLayout MakeLayout(const VkDescriptorType* types, uint32_t count, VkShaderStageFlags stages)
    {
        VkDescriptorSetLayoutBinding bindings[2] = {};
        for (uint32_t i = 0; i < count; ++i)
        {
            bindings[i].binding         = i;
            bindings[i].descriptorType  = types[i];
            bindings[i].descriptorCount = 1;
            bindings[i].stageFlags      = stages;
        }
        VkDescriptorSetLayoutCreateInfo info = {};
        info.sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        info.bindingCount = count;
        info.pBindings    = bindings;
        VkDescriptorSetLayout out = VK_NULL_HANDLE;
        return Check(s.dapi->CreateDescriptorSetLayout(s.device, &info, nullptr, &out), "vkCreateDescriptorSetLayout") ? out : VK_NULL_HANDLE;
    }

    bool Init()
    {
        if (s.ready) return true;
        if (s.failed) return false;
        const context::Handles* h = context::Get();
        if (!h || !h->dapi) return false;
        s.device = h->device;
        s.dapi   = h->dapi;
        const loader::Device& d = *s.dapi;

        VkShaderModuleCreateInfo module = {};
        module.sType    = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        module.codeSize = sizeof kSceneDepthComp;
        module.pCode    = kSceneDepthComp;
        if (!Check(d.CreateShaderModule(s.device, &module, nullptr, &s.comp), "vkCreateShaderModule (SceneDepth.comp)")) return false;

        const VkDescriptorType copyTypes[2] = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE };
        const VkDescriptorType drawTypes[1] = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER };
        s.copyLayout = MakeLayout(copyTypes, 2, VK_SHADER_STAGE_COMPUTE_BIT);
        s.drawLayout = MakeLayout(drawTypes, 1, VK_SHADER_STAGE_FRAGMENT_BIT);
        if (s.copyLayout == VK_NULL_HANDLE || s.drawLayout == VK_NULL_HANDLE) return false;

        VkPushConstantRange push = {};
        push.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        push.size       = sizeof(Push);
        VkPipelineLayoutCreateInfo layout = {};
        layout.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        layout.setLayoutCount         = 1;
        layout.pSetLayouts            = &s.copyLayout;
        layout.pushConstantRangeCount = 1;
        layout.pPushConstantRanges    = &push;
        if (!Check(d.CreatePipelineLayout(s.device, &layout, nullptr, &s.pipeLayout), "vkCreatePipelineLayout")) return false;

        VkComputePipelineCreateInfo compute = {};
        compute.sType        = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        compute.stage.sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        compute.stage.stage  = VK_SHADER_STAGE_COMPUTE_BIT;
        compute.stage.module = s.comp;
        compute.stage.pName  = "main";
        compute.layout       = s.pipeLayout;
        if (!Check(d.CreateComputePipelines(s.device, VK_NULL_HANDLE, 1, &compute, nullptr, &s.pipeline), "vkCreateComputePipelines")) return false;

        VkDescriptorPoolSize sizes[2] = {};
        sizes[0].type            = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        sizes[0].descriptorCount = 2 * kSlots;
        sizes[1].type            = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        sizes[1].descriptorCount = kSlots;
        VkDescriptorPoolCreateInfo pool = {};
        pool.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pool.maxSets       = 2 * kSlots;
        pool.poolSizeCount = 2;
        pool.pPoolSizes    = sizes;
        if (!Check(d.CreateDescriptorPool(s.device, &pool, nullptr, &s.pool), "vkCreateDescriptorPool")) return false;

        for (Slot& slot : s.slots)
        {
            VkDescriptorSetAllocateInfo alloc = {};
            alloc.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
            alloc.descriptorPool     = s.pool;
            alloc.descriptorSetCount = 1;
            alloc.pSetLayouts        = &s.copyLayout;
            if (!Check(d.AllocateDescriptorSets(s.device, &alloc, &slot.copySet), "vkAllocateDescriptorSets (copy)")) return false;
            alloc.pSetLayouts = &s.drawLayout;
            if (!Check(d.AllocateDescriptorSets(s.device, &alloc, &slot.drawSet), "vkAllocateDescriptorSets (draw)")) return false;
        }

        VkSamplerCreateInfo sampler = {};
        sampler.sType        = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        sampler.magFilter    = VK_FILTER_NEAREST;
        sampler.minFilter    = VK_FILTER_NEAREST;
        sampler.mipmapMode   = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sampler.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sampler.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if (!Check(d.CreateSampler(s.device, &sampler, nullptr, &s.nearest), "vkCreateSampler")) return false;

        s.ready = true;
        Write(Debug, "vulkan: scene depth: ready");
        return true;
    }
}

namespace gxvk::vk::scenedepth
{
    bool Copy()
    {
        const uint64_t serial = frame::Serial();
        const VkExtent2D current = frame::Extent();

        // The scene's depth only: a batch drawn into a texture (a portrait, the minimap) draws unfaded; a copy of that texture's
        // size would be read by the scene's batches at their own pixels.
        if (!frame::OnScene()) return false;

        // Once a frame: a refused copy isn't tried again the same frame (the batches draw unfaded); a copy of another size in
        // the same frame isn't made (the image can't be remade while the frame uses it).
        if (s.lastTry == serial) return s.lastOk && s.lastExtent.width == current.width && s.lastExtent.height == current.height;
        s.lastTry    = serial;
        s.lastExtent = current;
        s.lastOk     = false;

        if (!Init())
        {
            SetStatus("off: the copy could not be made");
            return false;
        }

        frame::EffectTarget t;
        if (!frame::BeginEffect(t))
        {
            char line[128];
            std::snprintf(line, sizeof line, "skipped: %s", frame::EffectRefusal());
            SetStatus(line);
            return false;
        }
        gxvk::vk::pipelines::ForgetBound();

        if (t.extent.width != s.logged.width || t.extent.height != s.logged.height)
        {
            Write(Debug, "vulkan: scene depth: copying a %ux%u target (frame extent %ux%u)", t.extent.width, t.extent.height, current.width, current.height);
            s.logged = t.extent;
        }

        if (!EnsureImage(t.extent))
        {
            SetStatus("off: no memory for the depth's copy");
            return false;
        }

        const loader::Device& d    = *s.dapi;
        VkCommandBuffer       cmd  = t.cmd;
        Slot&                 slot = s.slots[frame::Slot()];

        // The copy's set: this frame's depth (its view can change with the target) and our image.
        VkDescriptorImageInfo images[2] = {
            { s.nearest, t.depthView, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL },
            { VK_NULL_HANDLE, s.view, VK_IMAGE_LAYOUT_GENERAL },
        };
        VkWriteDescriptorSet writes[2] = {};
        for (uint32_t i = 0; i < 2; ++i)
        {
            writes[i].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[i].dstSet          = slot.copySet;
            writes[i].dstBinding      = i;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType  = i == 0 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            writes[i].pImageInfo      = &images[i];
        }
        d.UpdateDescriptorSets(s.device, 2, writes, 0, nullptr);

        // The batches' set names our image (again when the image was remade).
        if (slot.drawView != s.view)
        {
            VkDescriptorImageInfo read = { s.nearest, s.view, VK_IMAGE_LAYOUT_GENERAL };
            VkWriteDescriptorSet write = {};
            write.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            write.dstSet          = slot.drawSet;
            write.dstBinding      = 0;
            write.descriptorCount = 1;
            write.descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            write.pImageInfo      = &read;
            d.UpdateDescriptorSets(s.device, 1, &write, 0, nullptr);
            slot.drawView = s.view;
        }

        // Earlier frames' reads of our image done before we write it; the world's depth writes done before we read it.
        Barrier(cmd, s.image, VK_IMAGE_ASPECT_COLOR_BIT, s.layout, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT);
        s.layout = VK_IMAGE_LAYOUT_GENERAL;
        Barrier(cmd, t.depth, t.depthAspects, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT, VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);

        Push push = {};
        push.size[0] = static_cast<int32_t>(t.extent.width);
        push.size[1] = static_cast<int32_t>(t.extent.height);
        d.CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.pipeline);
        d.CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.pipeLayout, 0, 1, &slot.copySet, 0, nullptr);
        d.CmdPushConstants(cmd, s.pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof push, &push);
        d.CmdDispatch(cmd, (t.extent.width + 7) / 8, (t.extent.height + 7) / 8, 1);

        // Our image to the batches' pixels; the depth back for the world's draws.
        Barrier(cmd, s.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
        Barrier(cmd, t.depth, t.depthAspects, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
                VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);

        slot.copied = serial;
        s.lastUsed  = serial;
        s.lastOk    = true;
        SetStatus("copied");
        return true;
    }

    VkDescriptorSetLayout SetLayout()
    {
        return Init() ? s.drawLayout : VK_NULL_HANDLE;
    }

    VkDescriptorSet FrameSet(uint32_t slot, uint64_t serial)
    {
        if (!s.ready || slot >= kSlots || s.slots[slot].copied != serial) return VK_NULL_HANDLE;
        return s.slots[slot].drawSet;
    }

    const char* Status() { return s.status; }

    void Shutdown()
    {
        if (!s.dapi) return;
        const loader::Device& d = *s.dapi;
        DestroyImage();
        if (s.nearest != VK_NULL_HANDLE) d.DestroySampler(s.device, s.nearest, nullptr);
        if (s.pool != VK_NULL_HANDLE) d.DestroyDescriptorPool(s.device, s.pool, nullptr);
        if (s.pipeline != VK_NULL_HANDLE) d.DestroyPipeline(s.device, s.pipeline, nullptr);
        if (s.pipeLayout != VK_NULL_HANDLE) d.DestroyPipelineLayout(s.device, s.pipeLayout, nullptr);
        if (s.copyLayout != VK_NULL_HANDLE) d.DestroyDescriptorSetLayout(s.device, s.copyLayout, nullptr);
        if (s.drawLayout != VK_NULL_HANDLE) d.DestroyDescriptorSetLayout(s.device, s.drawLayout, nullptr);
        if (s.comp != VK_NULL_HANDLE) d.DestroyShaderModule(s.device, s.comp, nullptr);
        s = State();
    }
}
