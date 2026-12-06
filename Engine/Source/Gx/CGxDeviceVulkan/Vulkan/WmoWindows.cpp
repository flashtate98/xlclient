// SXC: the liquid windows (Vulkan/WmoWindows.hpp).
#include "Engine/Source/Gx/CGxDeviceVulkan/Vulkan/WmoWindows.hpp"

#include "Engine/Source/Gx/CGxDeviceVulkan/Vulkan/Frame.hpp"
#include "Engine/Source/Gx/CGxDeviceVulkan/Vulkan/Log.hpp"
#include "Engine/Source/Gx/CGxDeviceVulkan/Vulkan/Texture.hpp"
#include "Engine/Source/Gx/CGxDeviceVulkan/Vulkan/View.hpp"
#include "Engine/Source/Gx/CGxDeviceVulkan/Vulkan/Water.hpp"
#include "Engine/Source/Gx/Types.h"
#include "SXC/Wmo/Wmo.h"

#include <cstring>
#include <memory>
#include <vector>

namespace
{
    namespace frame     = gxvk::vk::frame;
    namespace pipelines = gxvk::vk::pipelines;
    namespace texture   = gxvk::vk::texture;

    // The glass's depth (WaterGlass.glsl): where the view enters a window (the nearest face toward the camera), where
    // it leaves one (the nearest face away from it), and the next window it enters after leaving the first. A row
    // taller than the scene: the frame shares a depth buffer between targets of one size, and the scene's own must
    // not be cleared.
    constexpr uint32_t kGlassLayers = 3;

    struct Glass
    {
        texture::Image image[kGlassLayers];
        uint64_t       drawn = 0;          // the frame they hold
        bool           loggedNoTarget = false;
    };
    Glass g;

    // A recorded draw, with the register files it pointed at (the device's, rewritten by the next draw).
    struct Window
    {
        pipelines::Draw    draw;
        pipelines::Draw    own;   // as our WMO shader would have drawn it: drawn so when there's no scene copy
        std::vector<float> vertexRegs;
        float              pixelRegs[pipelines::kPixelRows * 4] = {};
    };

    struct State
    {
        std::vector<std::unique_ptr<Window>> windows;
        uint64_t serial = 0;
        gxvk::vk::wmowindows::Stats stats;
    };
    State s;

    // A new frame's first draw kept: the last frame's go.
    void Begin(uint64_t serial)
    {
        if (s.serial == serial) return;
        s.windows.clear();
        s.serial = serial;
        s.stats.recorded = 0;
    }

    // A draw kept with the register files it points at.
    std::unique_ptr<Window> Keep(const pipelines::Draw& draw)
    {
        auto w = std::make_unique<Window>();
        w->draw = draw;
        const uint32_t rows = draw.vertexRowsUsed ? draw.vertexRowsUsed : draw.vertexRows;

        if (draw.vertexRegs)
        {
            // The module reads the whole register file it declares: the rows past the used ones as zeros.
            w->vertexRegs.assign(static_cast<size_t>(draw.vertexRows) * 4, 0.0f);
            std::memcpy(w->vertexRegs.data(), draw.vertexRegs, static_cast<size_t>(rows) * 4 * sizeof(float));
            w->draw.vertexRegs = w->vertexRegs.data();
        }

        if (draw.pixelRegs)
        {
            std::memcpy(w->pixelRegs, draw.pixelRegs, sizeof w->pixelRegs);
            w->draw.pixelRegs = w->pixelRegs;
        }

        w->own = w->draw;
        return w;
    }
}

namespace gxvk::vk::wmowindows
{
    void Record(const pipelines::Draw& draw, uint64_t serial)
    {
        Begin(serial);
        auto w = Keep(draw);
        // As Cataclysm's pass: the window's own shader over the scene, alpha-blended, the depth tested, not written, both sides.
        w->draw.vertex     = pipelines::VertexProgram::WmoWindow;
        w->draw.fragment   = pipelines::FragmentProgram::WmoWindow;
        w->draw.blend      = GxBlend_Alpha;
        w->draw.depthWrite = false;
        // Wmo/WindowCull: 0 both sides (FFX::SetupGx turns the culling off), 1 the faces toward the camera, 2 those away
        // (the device's cull 1 keeps the faces toward the camera, as the WMOs' own; their glass is two-sided, 0).
        w->draw.cull       = static_cast<uint32_t>(SXC::Wmo::WindowCull());
        s.windows.push_back(std::move(w));
        ++s.stats.recorded;
    }

    bool Flush(VkCommandBuffer cmd, uint64_t serial, uint32_t slot)
    {
        if (s.serial != serial || s.windows.empty())
        {
            s.windows.clear();
            return true;
        }

        s.stats.drawn = 0;
        s.stats.leftOut = 0;
        const bool copy = gxvk::vk::water::FrameSet(slot, serial) != VK_NULL_HANDLE;

        for (const auto& w : s.windows)
        {
            // Without this frame's copy (our water off, or refused): the material as our WMO shader draws it.
            if (pipelines::Record(cmd, frame::RenderPass(), frame::PassGeneration(), serial, slot, copy ? w->draw : w->own))
                ++(copy ? s.stats.drawn : s.stats.leftOut);
        }

        s.windows.clear();
        return copy;
    }

    bool Pending(uint64_t serial) { return s.serial == serial && !s.windows.empty(); }

    bool EnsureGlass()
    {
        const texture::Image* scene = frame::Scene();
        if (!scene || scene->extent.width == 0 || scene->extent.height == 0) return false;
        const VkExtent2D want = { scene->extent.width, scene->extent.height + 1 };

        for (texture::Image& image : g.image)
        {
            // Retired with this frame: the water's set (written at the frame's start) may name it still.
            if (image.handle != VK_NULL_HANDLE && (image.extent.width != want.width || image.extent.height != want.height))
            {
                frame::RetireImage(image, frame::Serial());
                g.drawn = 0;
            }

            if (image.handle == VK_NULL_HANDLE && !texture::CreateTarget(want.width, want.height, 1, false, scene->format, image))
            {
                if (!g.loggedNoTarget) gxvk::log::Write(gxvk::log::Warn, "vulkan: windows: no %ux%u glass target", want.width, want.height);
                g.loggedNoTarget = true;
                return false;
            }
        }

        return true;
    }

    bool GlassPossible(uint64_t serial)
    {
        return Pending(serial) && !gxvk::vk::view::Recording() && EnsureGlass();
    }

    bool DrawGlass(uint64_t serial, uint32_t slot, bool next)
    {
        // Not while the mirror records (its pass runs first).
        if (!GlassPossible(serial) || gxvk::vk::water::FrameSet(slot, serial) == VK_NULL_HANDLE) return false;
        const float clear[4] = {};   // w 0: no glass
        s.stats.glass = 0;

        // The faces toward the camera (the device's cull 1, as the WMOs' own), those away from it (cull 2), then (`next`:
        // the water's set names the first two, which that pass reads) the faces toward the camera beyond where the view
        // left the first window.
        for (uint32_t layer = 0; layer < (next ? kGlassLayers : 2u); ++layer)
        {
            VkCommandBuffer cmd = frame::BeginSecondary(g.image[layer]);
            if (!cmd) return false;

            for (const auto& w : s.windows)
            {
                pipelines::Draw c = w->draw;
                c.fragment   = layer == 2 ? pipelines::FragmentProgram::WmoGlassFar : pipelines::FragmentProgram::WmoGlass;
                c.blend      = GxBlend_Opaque;
                c.depthWrite = true;
                c.depthTest  = true;
                c.cull       = layer == 1 ? 2u : 1u;
                if (pipelines::Record(cmd, frame::RenderPass(), frame::PassGeneration(), serial, slot, c) && layer == 0) ++s.stats.glass;
            }

            const bool ran = frame::RunSecondary(g.image[layer], cmd, clear);
            // After vkCmdExecuteCommands the main buffer's bound state is undefined: its next draw binds it all again.
            pipelines::ForgetBound();
            if (!ran) return false;
        }

        g.drawn = serial;
        return true;
    }

    VkImageView GlassView(uint32_t side)
    {
        return side < kGlassLayers && g.image[side].handle != VK_NULL_HANDLE && g.drawn != 0 ? g.image[side].view : VK_NULL_HANDLE;
    }

    bool GlassDrawn(uint64_t serial) { return g.drawn == serial; }

    void Shutdown()
    {
        for (texture::Image& image : g.image)
            if (image.handle != VK_NULL_HANDLE) texture::DestroyIdle(image);
        g = Glass();
    }

    Stats GetStats() { return s.stats; }
}
