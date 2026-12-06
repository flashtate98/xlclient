#pragma once

#include <cstdint>

// Our projected-texture shader for retail (MD21) models' projected batches (batch flag 0x04; kb: modern-model-shaders,
// Particles and projected textures): the seam between CM2SceneRender::DrawProjected and the Vulkan device, as
// SXC::ModelShader is for ordinary batches. The device draws the terrain squares and doodads the projection paints with
// our program pair (Shaders/Projected.vert, Projected.frag) in place of the stock Color_Proj_Proj / Diffuse_Proj_Proj and
// Combiners_Mod_Mod, while one of those records is bound: retail's proj_* programs as WoW Forever's sources have them -
// t0, t0 x t1 x 2, or t0 x t1 x t2 x 4 by the batch's textures, t0 and t1 through their texture transforms, the height
// fade saturate(min(6h, 6 - 6h)), and nothing outside the box (retail draws a decal volume; 3.3.5 paints whole terrain
// squares, where a wrapping texture repeated in steps). 3.3.5 models keep the stock path. Main thread.
namespace SXC::ProjectedShader {
    // The setting Model/OurProjectedShader.
    bool OurShader();

    struct Batch {
        uint32_t textures = 1;   // 1-3: retail's single, two and three texture programs
        // The texture transforms of t0 and t1 (u' = u a + v b + c, v' = u d + v e + f; the M2 texture matrices as
        // CM2SceneRender::SetupRetailTextures picks them), identity without one.
        float transform[2][6] = { { 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f }, { 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f } };
        // The clip (min u, min v, max u, max v): the UV range the projected section's own vertices span. The texture matrix
        // reproduces the mesh's UVs (CM2Model::GetRegionBounds), so inside that range is the mesh's footprint; a wrapping
        // texture runs past 1 there, so not 0..1.
        float box[4] = { -1e30f, -1e30f, 1e30f, 1e30f };
    };

    void BeginDraw(const Batch& batch);
    void EndDraw();
    bool Drawing(Batch& batch);
}
