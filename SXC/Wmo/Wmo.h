#pragma once

#include <cstdint>
#include <vector>

class C3Vector;

// Our WMO shader (kb: our-shaders): the seam between the map object code and the Vulkan device. CMapObj::
// UnifiedRender announces the batch it draws (its material's shader id); the device draws it with our own
// WMO program pair (Shaders/Wmo.vert, Wmo.frag) instead of the translated records when the setting is on
// and the program covers that id. Main thread.
namespace SXC::Wmo {
    // The setting Wmo/OurShader (off until our shader matches the look of the translated ones).
    bool OurShader();

    // Around one draw of a unified WMO batch: the shader id the material is drawn with (after
    // CMapObj::CreateMaterial's fallbacks) and the material's own blend mode (a transition batch is drawn in
    // two passes with fixed blend modes 9 and 7, whatever the material's: an alpha-key one is cut all the same).
    // `layers`: which of 23's layers and heights the material has (MapObjCata::LayerMask).
    void BeginDraw(uint32_t shader, uint32_t materialBlend, const void* group, uint32_t layers);
    void EndDraw();

    // The batch's UV scroll (retail's MOUV: the first set's offset u, v, the second's), set before BeginDraw, cleared by
    // EndDraw; UvScroll is false without one.
    void SetUvScroll(const float* offsets);
    bool UvScroll(float out[4]);

    // How a retail WMO's antiportals cull ([Wmo] RetailAntiportals): 0 not at all, 1 3.3.5's rule (each triangle's top
    // edge a screen line hiding what's farther and lower). Stock WMOs keep 3.3.5's.
    int RetailAntiportals();
    // Whether the sun's shadow draws a retail WMO group by retail's rule ([Wmo] ShadowBatches): its shadow batches
    // (MOBS) where it has them, else its batches without the alpha-blended ones and materials with flag 0x100.
    bool ShadowBatches();
    // Where a retail WMO group's own ambient colour (MDAL) replaces the root's ([Wmo] GroupAmbient): 0 nowhere, 1 its
    // interior batches and what stands in it, 2 only what stands in it (units, doodads).
    int GroupAmbient();
    uint32_t DrawingLayers();

    // The batch being drawn now, if any: its shader id, the material's blend mode, its group.
    bool Drawing(uint32_t& shader, uint32_t& materialBlend, const void*& group);

    // A group's vertex data past 3.3.5's formats (Retail::PrepareWmoGroup's SXT3, SXT4 and SXC2; CMapObjGroup::
    // Create hands them over, CMap::FreeMapObjGroup releases them): the third and fourth UV sets (2 floats a
    // vertex) and Dragonflight's MOC2 (BGRA a vertex), copied. `serial` changes with every set, so the device
    // knows to upload again.
    struct GroupExtra {
        std::vector<float> uv3;
        std::vector<float> uv4;
        std::vector<uint32_t> weights;
        uint32_t vertices = 0;
        uint64_t serial = 0;
    };
    void SetGroupExtra(const void* group, uint32_t vertices, const float* uv3, uint32_t uv3Count, const float* uv4, uint32_t uv4Count,
                       const uint32_t* weights, uint32_t weightCount);
    void ReleaseGroup(const void* group);
    const GroupExtra* Extra(const void* group);

    // Whether our program draws this shader id (the ids not covered yet stay with the translated records).
    bool Covers(uint32_t shader);

    // Our reconstruction of the goblin city's windows (retail's 22 with six textures; its program isn't in any
    // file we can name, kb: our-shaders): the push block's four columns for Wmo.frag. Column 0: the curtains'
    // and the room's depths, whether the curtain mask is inverted, the room's glow; 1: the glass's UV scale and
    // how it sits over the rest (Wmo/ParallaxGlassMode); 2: the curtains' UV scale and offset; 3: the room's. From settings (Wmo/Parallax*), retail's values unknown.
    void ParallaxParams(float out[16]);

    // 16's terrain blend (ours: the terrain's layers under the WMO from SXC::Ground, mixed in by the blend colour's
    // alpha, and by nearness where it lies at or under the terrain): the push block's third and fourth columns for
    // Wmo.frag - the debug view, read inverted, on, the strength; the nearness blend on, its fade above, its ceiling
    // (Wmo/TerrainBlend*).
    void TerrainBlendParams(float out[8]);

    // The liquid windows, 10 and 14 (Cataclysm's portal effects FFXSubmarineWindow / FFXWaterWindow; kb: our-shaders):
    // the device records their draws and replays them after the water's scene copy (Vulkan/WmoWindows).
    // WindowParams: the push block's first column for WmoWindow.frag: 1 the water variant (Map.dbc's Underwater Map, as
    // Cataclysm picks 10 in Throne of the Tides), 0 the submarine's; the time: (ms mod 100000) x 1e-5; 1 when the client
    // has Cataclysm's bump texture (MapObjCata::WindowBump, else the shader makes its own ripples); 1 to fill the thick
    // glass's rim (Vulkan/WmoWindows' glass pass).
    void WindowParams(float out[4]);
    void SetWindowBump(bool have);
    // Which faces of the windows are drawn (Wmo/WindowCull), as the device's cull state: 0 both (Cataclysm's portal
    // effects; their materials are two-sided), 1 the faces toward the camera, 2 those away from it.
    int WindowCull();
    // The device's window pass and whether the frame has windows to draw (registered by the Vulkan device).
    using WindowPassFn = bool (*)();
    void SetWindowPass(WindowPassFn pending, WindowPassFn pass);
    // After all of the world's liquids (CWorldFrame, after CWorldScene::RenderLiquidPass), where the frame has windows:
    // asks for a fresh scene copy (the water's surface in it, seen through them), then draws them. Not before the transparent liquids:
    // a copy taken first leaves their draws without the near mesh (it's drawn by the draw that makes the copy: a hole
    // round the player, Seyri 2026-11-21). `cameraPos`: the world camera, as the water takes it.
    void DrawWindows(const C3Vector& cameraPos);

    // Retail's LOD groups (kb: modern-wmos; root MOHD flag 0x10, groups <root>_NNN_lodN.wmo): the level a group draws at
    // by the camera's distance to it (yd) and the root's numLod (the base counted: 3 = base, lod1, lod2); 0 the base.
    // [Wmo] LodGroups (live), LodDist (retail's wmoLodDist, 300) x LodDistScale (wmoLodDistScale); level n from n x
    // that distance [believed: retail documents only the one distance].
    uint32_t LodLevel(float distance, uint32_t numLod);
    // [Wmo] LodPerGroup: each group by its own distance (off: one level for the whole placed WMO, by the distance to its
    // box; the default, as mixed levels broke the mapping on large WMOs, Kul Tiras' prison 2026-11-23).
    bool LodPerGroup();
}
