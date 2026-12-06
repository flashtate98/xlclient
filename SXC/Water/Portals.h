// SXC: the water and the liquid windows (kb: features/render/underwater, Next 4). A WMO interior is dry unless
// below its own WMO water (Seyri); WMOs that look into the water have liquid windows (10, 14), and only those are
// handled: the world's water isn't drawn inside them (Water.frag, bounded by the windows' glass: Vulkan/WmoWindows).
// Here: whether the camera is inside such a hull and dry, and the hull's box (where no glass is in view, water
// inside the box is inside the hull).
#pragma once

#include <cstdint>

namespace SXC::Water {
    struct Waves;

    namespace Portals {
        // A new frame (CWorldScene's cull): the state is worked out again at the frame's first Fill.
        void Begin();

        // What the frame found (the Water panel).
        struct State {
            bool hull = false;           // the camera is inside a WMO with liquid windows
            bool inOwnWater = false;     // ... in one of its groups' own water
            bool dry = false;            // inside and dry: the world's water isn't drawn in its rooms
            bool underwaterMap = false;  // Map.dbc's Underwater Map (Flags 0x4000)
        };

        const State& Last();

        // The camera is inside a hull with liquid windows and dry (last frame's verdict, the handling on): the
        // terrain water's waterline doesn't apply to it (SXC/Water/Medium.cpp: no medium, no wet lens).
        bool CameraInDryHull();

        // The frame's state into the water's parameters (SXC::Water::FillWaves; worked out once a frame).
        void Fill(Waves& waves);

        // The Water panel's lines.
        void DrawPanel();
    }
}
